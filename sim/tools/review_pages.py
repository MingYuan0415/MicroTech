#!/usr/bin/env python3
"""Adversarial UI review harness for the MicroTech LVGL simulator.

Drives the sim agent through a per-page state matrix, dumps the widget tree,
runs geometry/state lint, and captures full-page PNG snapshots for the current
GUI review. It catches wrapped text, off-screen/unreachable controls, washed-out
disabled states, and fallback icons that structure-only assertions and single
happy-path screenshots miss. Snapshots are review artifacts, not versioned
baselines.

Capture is page-wide, not viewport-wide: a page taller than the viewport is
stitched from scroll stripes, so nothing below the fold is exempt. The lint
likewise walks every on-screen node, not only the folded-in ones: `flags.visible`
is LVGL's on-clip test and reads false for content inside a scroll container.

Spec schema (JSON):
  {
    "pages": [
      {"app": "settings", "page": "wifi", "root_page": "root",
       "states": [
         {"name": "idle_no_profile",
          "seed": [ {"cmd": "set_power", ...}, ... ],   # run_scenarios cmds
          "expect_visible": ["Wi-Fi 开关", "忘记网络"],
          "expect_absent": ["已删除"],  # forbidden stale/false-success copy
          "expect_rows": [["Wi-Fi", "已连接"]],  # exact labels in one visible button
          "expect_modal": ["忘记网络", "取消"],  # exact labels on the active sheet
          "single_line":    ["IP 地址", "状态"],   # must render as one line
          "balanced_prose": ["预计未来6小时内"],   # multi-line: no orphan tail
          "allow_truncation": ["SSID: "],          # deliberate DOTS prefixes
          "allow_disabled": ["忘记网络"],
          "allow_disabled_types": ["lv_switch"],   # unlabeled intentional
          "expect_image":   [],
          "expect_absent_image": [],
          "hardware_only": false}
       ]}
    ]
  }

Usage:
  python3 sim/tools/review_pages.py --spec sim/ci/review/spec.json
      [--pages settings/wifi,...] [--shots DIR]
      [--build build/sim] [--build-context PATH] [--port 0|N]
      [--no-launch] [--keep-sim] [--jobs N] [--report out.json]

Exit non-zero on any lint or driver failure. Snapshots are always written to
the selected shots directory and are never compared with a stored baseline.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import fcntl
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
MT_ROOT = os.path.dirname(os.path.dirname(TOOLS_DIR))
sys.path.insert(0, TOOLS_DIR)
import build_context as build_context_lib  # noqa: E402
from run_scenarios import Runner  # noqa: E402

INTERACTIVE = {'lv_button', 'lv_switch', 'lv_slider', 'lv_roller',
               'lv_checkbox', 'lv_dropdown'}


def _port_open(host, port):
    try:
        socket.create_connection((host, port), timeout=1).close()
        return True
    except OSError:
        return False


def _stop_sim(proc, runner):
    """Retire one headless session so the next page starts from boot."""
    if runner is not None and runner.sock is not None:
        try:
            runner.call('sim.exit', timeout=1)
        except Exception:
            pass
        runner.close()
    if proc is not None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


_PORT_RESERVATION_LOCK = None


def _allocate_port():
    """Return an unused loopback port reserved through simulator startup."""
    global _PORT_RESERVATION_LOCK
    locks = Path(os.environ.get('TMPDIR') or '/tmp')
    # Once reserved, only this port needs protection through startup.
    with (locks / 'microtech-sim-port-allocator.lock').open('w') as allocator:
        fcntl.flock(allocator, fcntl.LOCK_EX)
        while True:
            with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
                sock.bind(('127.0.0.1', 0))
                port = sock.getsockname()[1]
                reservation = (locks / ('microtech-sim-port-%d.lock' % port)).open('w')
                try:
                    fcntl.flock(reservation, fcntl.LOCK_EX | fcntl.LOCK_NB)
                except BlockingIOError:
                    reservation.close()
                    continue
                _PORT_RESERVATION_LOCK = reservation
                return port


def _release_port_allocator():
    global _PORT_RESERVATION_LOCK
    if _PORT_RESERVATION_LOCK is not None:
        _PORT_RESERVATION_LOCK.close()
        _PORT_RESERVATION_LOCK = None


def _launch_sim(build, port, work, log_path):
    # Concurrent reviews share the binary. Keep NVS and data private on
    # every boot, including page and fresh-state restarts.
    nvs = os.path.join(work, 'review_nvs')
    data = os.path.join(work, 'review_data')
    sd = os.path.join(work, 'sd')
    shutil.rmtree(nvs, ignore_errors=True)
    shutil.rmtree(sd, ignore_errors=True)
    shutil.rmtree(data, ignore_errors=True)
    os.makedirs(data, exist_ok=True)
    environment = dict(os.environ)
    environment['SIM_DATA_DIR'] = data
    try:
        with open(log_path, 'wb') as log:
            proc = subprocess.Popen(
                [os.path.join(build, 'microtech_sim'), '--headless', '--ci', '--setup-complete',
                 '--res-dir', os.path.join(build, 'sim_res_fs'),
                 '--nvs-dir', nvs, '--sd-dir', sd, '--out-dir', work,
                 '--agent-port', str(port)], stdout=log, stderr=subprocess.STDOUT,
                env=environment)
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                raise RuntimeError('sim exited during launch; see %s' % log.name)
            if _port_open('127.0.0.1', port):
                return proc
            time.sleep(0.01)
        _stop_sim(proc, None)
        raise RuntimeError('sim agent did not come up on port %d' % port)
    finally:
        _release_port_allocator()


def _descendant_texts(node):
    out = []
    if node.get('type') == 'lv_label' and node.get('text'):
        out.append(node['text'])
    for child in node.get('children') or []:
        out.extend(_descendant_texts(child))
    return out


def _descendant_semantics(node):
    out = []
    semantic_id = node.get('image_semantic_id')
    if semantic_id and semantic_id != 'dynamic':
        out.append(semantic_id)
    for child in node.get('children') or []:
        out.extend(_descendant_semantics(child))
    return out


# Kinsoku sets mirrored from app_ui_wrap_prose(): a line must not start with
# closing punctuation and must not end with an opener.
FORBIDDEN_START = '，。、；：！？）】」』…'
FORBIDDEN_END = '（【「『《'

LONG_MODE_WRAP = 0


def _lines(lab):
    return [ln['text'] for ln in (lab.get('lines') or []) if ln.get('text')]


def _line_count(lab):
    lines = _lines(lab)
    if lines:
        return len(lines)
    lh = (lab.get('styles') or {}).get('line_height')
    h = (lab.get('coords') or {}).get('h', 0)
    return 2 if (lh and h > lh * 1.5 + 2) else 1


def _clusters(text):
    return sum(1 for b in text.encode('utf-8') if (b & 0xC0) != 0x80)


def _visible_labels(tree):
    return [n for n in _walk_on_screen(tree)
            if n.get('type') == 'lv_label' and n.get('text')]


def _walk_on_screen(node):
    """Yield every node outside a hidden subtree, folded-in or not.

    `flags.visible` is LVGL's on-clip test (`lv_obj_area_is_visible`): a node
    inside a scroll container reports `false` once it sits past the fold, so a
    visible-only walk silently drops exactly the content this review exists to
    check. Only `flags.hidden` marks a genuinely hidden subtree.
    """
    for node, _ancestors, in_hidden in _walk_annotated(node):
        if not in_hidden:
            yield node


MIN_OWNER_SIDE = 64
MIN_OWNER_SPAN = 128
# LVGL treats a drag shorter than its scroll limit as a tap, so a tail at or
# below that limit cannot be brought on screen by a stripe drag.
# Keep in step with LV_INDEV_DEF_SCROLL_LIMIT (sim/lv_conf.h).
MIN_REACHABLE_TRAVEL = 10
# A modal panel paints its own rounded top and bottom edge inside the frame.
# When the panel's content is stitched into a taller canvas, those edge rows
# must not be repeated mid-page: they read as a seam cutting through a control
# row. Exclude the band from every intermediate stripe and let the next stripe
# paint the same content rows from its clean interior instead.
MODAL_EDGE_BAND = 36


def _modal_scope(tree, vw, vh):
    """Return the full-screen modal surface node, if any.

    A modal scrim is a full-screen floating clickable object. The page content
    behind it may also be scrollable, so full-page capture must search only the
    modal surface: dragging the page behind the scrim cannot move the visible
    surface and would truncate the capture.
    """
    modal = None
    for node, _ancestors, in_hidden in _walk_annotated(tree):
        if in_hidden:
            continue
        flags = node.get('flags') or {}
        box = node.get('coords') or {}
        if (flags.get('floating') and flags.get('clickable') and
                box.get('w', 0) >= vw and box.get('h', 0) >= vh):
            modal = node
    return modal


def _review_tree(runner):
    """Read the composed screen, including system-layer overlays."""
    return runner.call('sim.tree', {'include_layers': True})['tree']


def _scroll_owner(tree, vw, vh, allow_embedded=False):
    """Pick the page scroller whose content should be captured in full.

    Prefers a node that starts at the fold (a page content area) over one
    nested inside it, so the outermost page scroller wins; ties break on the
    longest travel. A normal page scroller must reach the viewport bottom: that
    is the case where content is cut off by the screen, which a scroll stripe
    can recover. A list whose box sits inside the viewport clips its rows by
    itself, and appending them under the page would misrepresent it.

    Full-screen modal surfaces need one exception. Their internal panel can be
    inset from the screen edges while still being the only element that owns a
    long page; the control center is such a surface. `allow_embedded` keeps
    that visible panel eligible, but still rejects fixed lists that do not
    intersect the viewport.

    Returns `(coords, above, below)`: the current offset and how far the content
    extends above and below the viewport. Below is needed even when it is 0: a
    page seeded at the very bottom reports `below == 0` while still being taller
    than the viewport.
    """
    candidates = []
    for node, ancestors, in_hidden in _walk_annotated(tree):
        if in_hidden:
            continue
        flags = node.get('flags') or {}
        scroll = node.get('scroll') or {}
        coords = node.get('coords') or {}
        if not flags.get('scrollable'):
            continue
        if not scroll.get('dir', 0) & 12:  # LV_DIR_VER
            continue
        wide, tall = coords.get('w', 0), coords.get('h', 0)
        if min(wide, tall) < MIN_OWNER_SIDE:
            continue
        if max(wide, tall) < MIN_OWNER_SPAN:
            continue
        if allow_embedded:
            if (coords.get('y', 0) >= vh or
                    coords.get('y', 0) + tall <= 0):
                continue
            # The panel itself is shallower than any list embedded in it.
            anchor = len(ancestors)
        else:
            if (coords.get('y', 0) + tall) < vh:
                # Only a box that fully reaches the viewport bottom leaves no
                # canvas row unpainted.
                continue
            anchor = 0 if coords.get('y', 0) >= vh * 0.05 else 1
        below = max(0, scroll.get('bottom', 0))
        above = max(0, scroll.get('top', 0))
        if (below + above) <= 0:
            continue
        candidates.append((anchor, -(below + above), coords, above, below))
    if not candidates:
        return None
    best = min(candidates, key=lambda c: c[:2])
    return best[2], best[3], best[4]


def _capture_full_page(runner, name, vw, vh, wait_idle=True, tree=None):
    """Screenshot the whole scrollable page, stitching past-the-fold rows.

    Each stripe is pasted at `offset + box.y`, so the content band always lands
    on the same canvas rows and later stripes fill only rows no earlier stripe
    reached. Returns (path, note); `note` is None when the capture was a plain
    screenshot.
    """
    from PIL import Image

    def _shot(shot_name):
        return runner.call('sim.screenshot',
                           {'name': shot_name,
                            'wait_idle': wait_idle})['path']

    if tree is None:
        tree = _review_tree(runner)
    modal_scope = _modal_scope(tree, vw, vh)
    modal = modal_scope is not None
    owner = _scroll_owner(modal_scope if modal else tree, vw, vh,
                          allow_embedded=modal)
    if owner is None:
        if modal:
            return _shot(name + '.png'), 'modal surface: single frame'
        return _shot(name + '.png'), None
    box, _offset, below = owner

    def _plain():
        return _shot(name + '.png'), None

    if below <= MIN_REACHABLE_TRAVEL and _offset <= 0:
        # Content fits, or its whole tail is within LVGL's scroll limit and so
        # is unreachable by construction: keep the faithful single frame.
        return _plain()
    remaining = below
    if _offset > 0:
        # Anchor at the top so the canvas has no unpainted rows. Skipped when
        # already at the top: a pointless downward drag just bounces off the
        # elastic edge, and reading the tree mid-settle reports `below == 0`.
        anchored = _scroll_to_top(runner, box, vw, vh,
                                  allow_embedded=modal)
        if anchored is None:
            # Without a verified top anchor a composite would be misaligned;
            # the single frame is the honest artifact instead.
            frame, _ = _plain()
            return frame, 'full-page skipped: page top not reachable'
        remaining = anchored[2]

    step = max(40, (box['h'] - 24) // 5)
    stripe_limit = max(40, (remaining + step - 1) // step + 2)

    stripes = []
    y_off = 0
    for index in range(stripe_limit):
        stripes.append((y_off, _shot('%s__%02d.png' % (name, index))))
        if remaining <= 0:
            break
        # Leave room for LVGL momentum and the rounded edges of modal panels.
        _scroll_owner_drag(runner, box, step, vw, vh, modal)
        runner.call('sim.wait_idle', {'timeout_ms': 4000})
        fresh = _scroll_owner(_review_tree(runner), vw, vh,
                              allow_embedded=modal)
        if fresh is None or fresh[1] <= y_off:
            break
        remaining, y_off = fresh[2], fresh[1]
    else:
        raise RuntimeError('full-page capture did not settle after %d stripes'
                           % stripe_limit)
    if remaining > MIN_REACHABLE_TRAVEL:
        # The stripe loop stopped with content still reachable; a shorter canvas
        # would silently drop it.
        raise RuntimeError('full-page capture stopped %d px short of the bottom'
                           % remaining)

    canvas = Image.new('RGB', (vw, vh + y_off), (0, 0, 0))
    canvas.paste(Image.open(stripes[0][1]).convert('RGB'), (0, 0))
    # Content rows painted so far. The closing rows of every stripe carry the
    # panel's rounded bottom edge, which must not land in the middle of the
    # expanded page, so only the clean interior counts as painted.
    painted = max(0, box['h'] - MODAL_EDGE_BAND) if modal else box['h']
    for index, (offset, path) in enumerate(stripes[1:], 1):
        last = index == len(stripes) - 1
        content_start = offset + (MODAL_EDGE_BAND if modal else 0)
        content_end = offset + box['h']
        if modal and not last:
            content_end -= MODAL_EDGE_BAND
        if content_end <= painted:
            continue
        start = max(content_start, painted)
        if start > painted:
            raise RuntimeError('full-page capture left %d content rows unpainted'
                               % (start - painted))
        source_top = box['y'] + (start - offset)
        source_bottom = box['y'] + (content_end - offset)
        canvas.paste(Image.open(path).convert('RGB').crop(
            (0, source_top, vw, source_bottom)), (0, box['y'] + start))
        painted = content_end
    content_end = box['y'] + box['h'] + y_off
    if box['y'] + painted != content_end:
        raise RuntimeError('full-page capture painted %d of %d content rows'
                           % (box['y'] + painted, content_end))
    lower_chrome = vh - (box['y'] + box['h'])
    if lower_chrome > 0:
        # An inset modal panel still needs the screen rows below it. They do not
        # scroll, so append the final stripe's untouched lower chrome below the
        # expanded panel.
        tail = Image.open(stripes[-1][1]).convert('RGB').crop(
            (0, box['y'] + box['h'], vw, vh))
        canvas.paste(tail, (0, content_end))
    if content_end + lower_chrome != vh + y_off:
        raise RuntimeError('full-page capture painted %d of %d canvas rows'
                           % (content_end + lower_chrome, vh + y_off))
    out = os.path.join(os.path.dirname(stripes[0][1]), name + '_full.png')
    canvas.save(out)
    for _offset, path in stripes:
        try:
            os.unlink(path)
        except OSError:
            pass
    return out, ('page content %d px in a %d px viewport (+%d px folded)'
                 % (box['h'] + y_off, box['h'], y_off))


def _scroll_owner_drag(runner, box, distance, vw, vh, allow_embedded=False):
    """Drag the owner's content by `distance` panel pixels (positive scrolls up).

    The finger travels the long way inside the panel for the given direction:
    scrolling the content up starts near the panel bottom, scrolling it back to
    the top starts near the panel top. Starting at the far end for a negative
    distance would leave `start == end`, which LVGL reads as a tap and never
    scrolls. The press x sits inside the content rows: a press in the page's
    side padding does not start a scroll at all (measured: x >= 340 on a
    368-wide page leaves `scroll.y` unchanged), and the left edge strip belongs
    to the edge-back gesture. Rows are inset from the box, so their horizontal
    middle is off any trailing switch or chevron.

    Momentum continues after the finger is released. Step frames until the
    owner offset is stable for two consecutive frames so full-page stitching
    never samples a moving page.
    """
    x = box['x'] + box['w'] // 2
    if distance >= 0:
        start = min(box['y'] + box['h'] - 12, vh - 8)
    else:
        # The top edge of a full-screen viewport opens the control center.
        start = max(box['y'] + 12, 32)
    end = max(8, min(vh - 8, start - distance))
    moves = max(4, min(12, abs(distance) // 24))
    runner.call('sim.touch', {'action': 'down', 'x': x, 'y': start})
    for i in range(1, moves + 1):
        runner.call('sim.touch', {'action': 'move', 'x': x,
                                  'y': start + (end - start) * i // moves})
        runner.call('sim.step', {'ms': 33})
    runner.call('sim.touch', {'action': 'up', 'x': x, 'y': end})
    previous = None
    stable = 0
    for _ in range(40):
        runner.call('sim.step', {'ms': 33})
        fresh = _scroll_owner(_review_tree(runner), vw, vh, allow_embedded)
        offset = fresh[1] if fresh is not None else None
        if offset == previous:
            stable += 1
        else:
            stable = 0
        previous = offset
        if stable >= 2:
            break
    runner.call('sim.wait_idle', {'timeout_ms': 4000})


def _scroll_to_top(runner, box, vw, vh, allow_embedded=False):
    """Anchor the page scroller at its top, undoing any mid-scroll seed.

    The finger can only travel one panel height per drag, so a deep seed needs
    several passes; over-dragging is safe because the scroll clamps at the top.
    Returns the owner reading once offset 0 is reached, else None: a caller that
    assumed 0 anyway would misalign every stripe.
    """
    for _ in range(6):
        fresh = _scroll_owner(_review_tree(runner), vw, vh,
                              allow_embedded=allow_embedded)
        if fresh is None:
            return None
        if fresh[1] <= 0:
            return fresh
        _scroll_owner_drag(runner, box, -box['h'], vw, vh,
                           allow_embedded=allow_embedded)
        runner.call('sim.wait_idle', {'timeout_ms': 4000})
    return None


def _walk_annotated(node, ancestors=(), in_hidden=False):
    flags = node.get('flags') or {}
    hidden = in_hidden or bool(flags.get('hidden'))
    yield node, ancestors, hidden
    for child in ((node.get('children') or []) +
                  (node.get('overlays') or [])):
        yield from _walk_annotated(child, ancestors + (node,), hidden)


_AXES = (('x', 'w', 'left', 'right', 3), ('y', 'h', 'top', 'bottom', 12))


def _fit_axis(node, ancestors, axis, start, extent):
    """Possible starts for a span after scroll travel and ancestor clips."""
    coord, size, before, after, direction = axis
    low = high = start
    child = node
    for parent in reversed(ancestors):
        flags = parent.get('flags') or {}
        scroll = parent.get('scroll') or {}
        if (flags.get('scrollable') and scroll.get('dir', 0) & direction
                and not (child.get('flags') or {}).get('floating')):
            low -= max(0, scroll.get(after, 0))
            high += max(0, scroll.get(before, 0))
        child = parent
        box = parent.get('coords') or {}
        extra = 0
        if flags.get('overflow_visible'):
            extra = (parent.get('styles') or {}).get('ext_draw_size')
        if size not in box or extra is None:
            continue
        low = max(low, box.get(coord, 0) - extra - 2)
        high = min(high, box.get(coord, 0) + box[size] + extra - extent + 2)
        if low > high:
            break
    return low, high


def _reachable(node, ancestors, vw, vh):
    """A control must fit intact in each axis at an attainable position."""
    coords = node.get('coords') or {}
    for axis, limit in zip(_AXES, (vw, vh)):
        start = coords.get(axis[0], 0)
        extent = coords.get(axis[1], 0)
        low, high = _fit_axis(node, ancestors, axis, start, extent)
        if max(low, -2) > min(high, limit - extent + 2):
            return False
    return True


def _build_profile(build):
    """Match review pages to the Apps compiled into this simulator."""
    try:
        profile = (Path(build) / 'mt_product_profile.h').read_text(encoding='utf-8')
    except OSError:
        return '', None
    product = re.search(r'^#define MT_PRODUCT_NAME "([^"]+)"', profile, re.M)
    apps = re.findall(r'^#define MT_PRODUCT_HAS_(\w+)_APP 1$', profile, re.M)
    return product[1] if product else '', {app.lower() for app in apps} or None


def _apply_product_overrides(spec, product, apps=None):
    """Apply the selected product's review expectations to the shared spec."""
    overrides = (spec.get('product_overrides') or {}).get(product, {})
    skip_pages = set(overrides.get('skip_pages') or [])
    state_overrides = overrides.get('states') or {}
    pages = []
    for page in spec['pages']:
        page_key = '%s/%s' % (page['app'], page.get('page', 'root'))
        if page_key in skip_pages or (apps is not None and page['app'] not in apps):
            continue
        for state in page.get('states', []):
            state_key = '%s/%s' % (page_key, state['name'])
            override = state_overrides.get(state_key) or {}
            state.update(override.get('replace') or {})
            remove = set(override.get('expect_visible_remove') or [])
            if remove:
                state['expect_visible'] = [
                    item for item in state.get('expect_visible', [])
                    if item not in remove
                ]
            additions = override.get('allow_truncation_add') or []
            if additions:
                state['allow_truncation'] = list(
                    state.get('allow_truncation', [])
                ) + additions
        pages.append(page)
    spec['pages'] = pages
    return spec


def _selected_pages(spec, pages, names=()):
    requested = set(pages.split(',')) if pages else None
    available = {'%s/%s' % (p['app'], p.get('page', 'root')): p
                 for p in spec['pages']}
    if requested and requested - available.keys():
        raise ValueError('unknown pages: %s' % ', '.join(sorted(requested - available.keys())))
    selected = [p for key, p in available.items() if not requested or key in requested]
    if names:
        wanted = set(names)
        available_states = {state['name'] for page in selected for state in page['states']}
        unknown = wanted - available_states
        if unknown:
            raise ValueError('unknown states: %s' % ', '.join(sorted(unknown)))
        selected = [dict(page, states=[state for state in page['states'] if state['name'] in wanted])
                    for page in selected]
        selected = [page for page in selected if page['states']]
    if not any(not state.get('hardware_only') for page in selected for state in page['states']):
        skipped = [f"{page['app']}/{page.get('page', 'root')}/{state['name']}"
                   for page in selected for state in page['states']]
        raise ValueError('no simulator states; hardware required, not verified: ' + ', '.join(skipped))
    return selected


def _wait_idle(runner):
    result = runner.call('sim.wait_idle', {'timeout_ms': 5000})
    if result.get('idle') is not True:
        raise RuntimeError('sim.wait_idle timed out: %r' % result)


def _lint_labels(tree, state):
    """Label display rules: one-line identity, clipping, truncation, prose.

    Every rule reads the rendered structure (long mode, line count, per-line
    text) rather than the raw string, because LVGL's wrap never touches
    `text` and DOTS rewrites it in place.
    """
    v = []
    allow_truncation = tuple(state.get('allow_truncation', []))
    balanced = state.get('balanced_prose', [])
    single_line = state.get('single_line', [])

    for node, ancestors, in_hidden in _walk_annotated(tree):
        if in_hidden or (node.get('type') != 'lv_label' or not node.get('text')):
            continue
        text = node['text']
        long_mode = node.get('long_mode', LONG_MODE_WRAP)
        lines = _lines(node)
        count = _line_count(node)

        for selector in single_line:
            if selector in text and count != 1:
                v.append('wrapped single-line %r (%d lines): %r'
                         % (selector, count, text))

        if 'lines_complete' not in node or node['lines_complete'] is not True:
            v.append('incomplete rendered lines %r' % text)

        if long_mode == LONG_MODE_WRAP:
            if node.get('content_h') is None:
                v.append('missing label content_h %r' % text)
            elif lines:
                lh = (node.get('styles') or {}).get('line_height') or 0
                ls = node.get('line_space') or 0
                content_h = node['content_h']
                need = len(lines) * lh + (len(lines) - 1) * ls if lh else 0
                if lh and len(lines) > 1 and need > content_h + 2:
                    v.append('clipped text %r: %d lines need %d px, content is %d px'
                             % (text, len(lines), need, content_h))
            coords = node.get('coords') or {}
            # Long prose can be read in several scroll positions. Each
            # edge needs to be reachable, even when both cannot fit at once.
            for axis in _AXES:
                start = coords.get(axis[0], 0)
                end = start + coords.get(axis[1], 0)
                for edge in (start, end):
                    low, high = _fit_axis(node, ancestors, axis, edge, 0)
                    if low > high:
                        v.append('clipped by parent %r: label %s [%d, %d), '
                                 'edge %d unreachable' % (text, axis[0], start, end, edge))
                        break
        if text.endswith('...') and not text.startswith(allow_truncation):
            v.append('truncated text %r' % text)

        for selector in balanced:
            if selector not in text or count < 2 or not lines:
                continue
            last = lines[-1]
            if _clusters(last) < 3:
                v.append('orphan tail %r on %r' % (last, selector))
            for i, line in enumerate(lines):
                if i > 0 and line[0] in FORBIDDEN_START:
                    v.append('line opens with %r: %r' % (line[0], line))
                if i < len(lines) - 1 and line[-1] in FORBIDDEN_END:
                    v.append('line ends with %r: %r' % (line[-1], line))
    return v


def _lint_scoped_text(tree, state, vw, vh):
    """Check exact labels visible together, excluding folded and covered rows."""
    if not (state.get('expect_rows') or state.get('expect_modal')):
        return []
    modal = _modal_scope(tree, vw, vh)
    labels = set()
    rows = {}
    for node, ancestors, hidden in _walk_annotated(modal or tree):
        if (hidden or node.get('type') != 'lv_label' or
                not (node.get('flags') or {}).get('visible')):
            continue
        text = node.get('text')
        labels.add(text)
        for owner in reversed(ancestors):
            if owner.get('type') == 'lv_button':
                rows.setdefault(id(owner), set()).add(text)
                break
    errors = []
    for expected in state.get('expect_modal', []):
        if modal is None or expected not in labels:
            errors.append('missing exact modal text %r' % expected)
    for expected in state.get('expect_rows', []):
        if not any(set(expected) <= row for row in rows.values()):
            errors.append('missing exact row %r' % expected)
    return errors


def _lint(tree, page, state, vw, vh):
    v = []
    labels = _visible_labels(tree)
    joined = ' | '.join(l.get('text', '') for l in labels)

    for want in state.get('expect_visible', []):
        if want not in joined:
            v.append('missing expected text %r' % want)
    for forbidden in state.get('expect_absent', []):
        if forbidden in joined:
            v.append('unexpected text %r' % forbidden)

    v.extend(_lint_scoped_text(tree, state, vw, vh))
    v.extend(_lint_labels(tree, state))

    allow_disabled = state.get('allow_disabled', [])
    allow_disabled_types = state.get('allow_disabled_types', [])
    for node, ancestors, in_hidden in _walk_annotated(tree):
        flags = node.get('flags') or {}
        coords = node.get('coords') or {}
        state_flags = node.get('state') or {}
        interactive = (node.get('type') in INTERACTIVE
                       or flags.get('clickable'))
        if not interactive or in_hidden or flags.get('hidden'):
            continue
        if not _reachable(node, ancestors, vw, vh):
            v.append('unreachable control %s at %r' % (node.get('type'), coords))
        if state_flags.get('disabled'):
            texts = _descendant_texts(node)
            semantics = _descendant_semantics(node)
            allowed = (any(any(a in t for a in allow_disabled)
                           for t in texts) or
                       any(s in allow_disabled for s in semantics))
            if node.get('type') not in allow_disabled_types and not allowed:
                v.append('unexpected disabled control %s %r'
                         % (node.get('type'), texts[:1]))

    for node in _walk_on_screen(tree):
        if node.get('type') == 'lv_image':
            sid = node.get('image_semantic_id')
            if sid == 'unknown':
                v.append('fallback/unknown image node visible')

    present_images = {n.get('image_semantic_id') for n in _walk_on_screen(tree)
                      if n.get('type') == 'lv_image'}
    for want in state.get('expect_image', []):
        if want not in present_images:
            v.append('expected image %s not shown' % want)
    for forbidden in state.get('expect_absent_image', []):
        if forbidden in present_images:
            v.append('unexpected image %s' % forbidden)
    return v


def _session_ownership(no_launch, port_busy, port):
    """Decide how this run gets a sim agent, or fail instead of attaching.

    A busy port means some other session already owns the agent: a leftover dev
    sim or a second review run. Attaching to it silently would drive a tree
    someone else navigates, with per-page isolation off and no fixture seed, so
    the captures stop describing the page under review and the failures move
    between runs. run_ci.sh fails fast for the same reason; an operator who
    really wants the external session asks for it explicitly with --no-launch.

    Returns True when the caller must launch and own a sim process. Raises
    ValueError when the port is occupied and --no-launch was not requested.
    """
    if no_launch:
        return False
    if port_busy:
        raise ValueError(
            'port %d already has a live agent (stop the dev/review session '
            'or pass --no-launch to drive it deliberately)' % port)
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--spec', default='sim/ci/review/spec.json')
    ap.add_argument('--build', default='build/sim')
    ap.add_argument('--shots', default=None)
    ap.add_argument('--save-trees', action='store_true',
                    help='save the composed first-viewport tree for each state')
    ap.add_argument('--build-context', default=None,
                    help='explicit build manifest for the reviewed artifact')
    ap.add_argument('--port', type=int, default=0,
                    help='agent port; 0 allocates an isolated loopback port')
    ap.add_argument('--pages', default=None, help='app/page,app/page filter')
    ap.add_argument('--state', action='append', default=[],
                    help='state name filter (repeatable; for targeted review)')
    ap.add_argument('--no-launch', action='store_true')
    ap.add_argument('--data-dir', default=None,
                    help='storage root of the external simulator when using '
                         '--no-launch; required for notes seeding unless '
                         'SIM_DATA_DIR is set (owned sessions use review_data)')
    ap.add_argument('--keep-sim', action='store_true',
                    help='leave the sim running after the review for interactive '
                         'probing instead of sending sim.exit')
    ap.add_argument('--report', default=None)
    ap.add_argument('--jobs', type=int, choices=range(1, 9), default=1,
                    help='review up to N pages in isolated simulators')
    args = ap.parse_args()
    if args.jobs > 1 and (args.port or args.no_launch or args.keep_sim or
                          args.data_dir is not None):
        ap.error('--jobs > 1 requires isolated sessions with automatic ports')
    if args.no_launch and not args.port:
        ap.error('--no-launch requires an explicit --port')
    if args.data_dir is not None and not args.no_launch:
        ap.error('--data-dir is only used with --no-launch')
    profile_dir = args.build
    if args.no_launch and args.build_context:
        context = _load_build_context(args.shots, args.build, args.build_context)
        if context:
            profile_dir = Path(_context_artifact_path(context)).parent
    with open(args.spec, encoding='utf-8') as handle:
        spec = _apply_product_overrides(json.load(handle), *_build_profile(profile_dir))
    try:
        spec['pages'] = _selected_pages(spec, args.pages, args.state)
        _session_ownership(args.no_launch, args.port and
                           _port_open('127.0.0.1', args.port), args.port)
    except ValueError as error:
        ap.error(str(error))
    if args.shots is None:
        os.makedirs(args.build, exist_ok=True)
        args.shots = tempfile.mkdtemp(prefix='review-', dir=args.build)
    os.makedirs(args.shots, exist_ok=True)

    pages = spec['pages']
    if args.jobs == 1 or len(pages) == 1:
        report = _review_session(args, spec)
    else:
        # Start pages with more fixture steps early. Keep the report in spec
        # order even when the workers finish in a different order.
        def cost(index):
            return sum(1 + len(state.get('seed', []))
                       for state in pages[index]['states'])

        with ProcessPoolExecutor(max_workers=min(args.jobs, len(pages))) as pool:
            jobs = {i: pool.submit(_review_page, args, pages[i])
                    for i in sorted(range(len(pages)), key=cost, reverse=True)}
            reports = [jobs[i].result() for i in range(len(pages))]
        report = _merge_reviews(reports)
    sys.exit(_report_review(args, report))


def _review_page(args, page):
    key = '%s__%s' % (page['app'], page.get('page', 'root'))
    log_path = Path(args.shots) / (key + '.log')
    try:
        report = _review_session(args, {'pages': [page]}, log_path)
    except Exception as error:
        return {'checked': 0, 'snapshots': 0, 'hardware_only': [],
                'failures': ['%s: driver error: %s' % (key, error)],
                'viewport': None, 'build_context': None, 'build_context_error': None}
    if not report['failures']:
        log_path.unlink(missing_ok=True)
    return report


def _review_session(args, spec, log_path=None):
    proc = None
    owns_sim = not args.no_launch
    # The SD mount and weather cache paths must fit 64 and 128 bytes.
    # Only finished screenshots and trees use the caller's evidence directory.
    work = tempfile.mkdtemp(prefix='mt-review-') if owns_sim else None
    log_path = log_path or Path(args.shots) / 'review_sim.log'
    runner = Runner('127.0.0.1', args.port, work or args.shots)
    runner.data_dir = (os.path.join(work, 'review_data') if owns_sim
                       else (args.data_dir or os.environ.get('SIM_DATA_DIR')))

    def boot():
        nonlocal proc
        if proc is not None:
            _stop_sim(proc, runner)
        runner.port = args.port or _allocate_port()
        proc = _launch_sim(args.build, runner.port, work, log_path)
        runner.connect()

    try:
        if owns_sim:
            boot()
        else:
            runner.connect()
        return _run_spec(runner, spec, args, boot if owns_sim else None)
    finally:
        if owns_sim and not args.keep_sim:
            # Close the RPC socket before waiting for the server's client thread.
            _stop_sim(proc, runner)
            shutil.rmtree(work, ignore_errors=True)
        elif owns_sim:
            print('sim port=%d storage=%s' % (runner.port, work))
        runner.close()


def _viewport_from_ping(ping):
    """Return the live simulator viewport from a sim.ping response."""
    try:
        vw = int(ping['width'])
        vh = int(ping['height'])
    except (KeyError, TypeError, ValueError) as error:
        raise RuntimeError('sim.ping did not report a valid viewport') from error
    if vw <= 0 or vh <= 0:
        raise RuntimeError('invalid simulator viewport %dx%d' % (vw, vh))
    return vw, vh


def _runtime_identity(build):
    """Observe an artifact without attributing it to the current checkout."""
    build = os.path.abspath(os.path.expanduser(str(build)))
    artifact = os.path.join(build, 'microtech_sim')
    if not os.path.isfile(artifact):
        return None
    try:
        return build_context_lib.collect(
            build_context_lib.Path(build),
            build_context_lib.Path(artifact),
            'runtime')
    except (OSError, ValueError):
        return None


def _sha256_file(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def _context_artifact_path(context):
    artifact = context.get('artifact', '')
    if not isinstance(artifact, str) or not artifact:
        return None
    if not os.path.isabs(artifact):
        artifact = os.path.join(MT_ROOT, artifact)
    return os.path.abspath(artifact)


def _context_process_error(context, ping, require_binary=False):
    """Check the live process binary when sim.ping exposes its pid.

    On Linux /proc/<pid>/exe resolves the executable actually serving the
    socket, so an external --no-launch simulator can be verified against the
    reviewed artifact even when its build directory is not --build. Platforms
    without /proc need sufficient identity from sim.ping.
    """
    pid_value = ping.get('pid')
    unavailable = ('sim.ping has no config_target and the live binary cannot be verified'
                   if require_binary else None)
    if isinstance(pid_value, bool) or not isinstance(pid_value, (int, float)):
        return unavailable
    try:
        pid = int(pid_value)
    except (TypeError, ValueError, OverflowError):
        return unavailable
    if pid != pid_value or pid <= 0:
        return unavailable
    process_path = '/proc/%d/exe' % pid
    if not os.path.exists(process_path):
        return unavailable
    expected = str(context.get('artifact_sha256') or '')
    if not expected:
        return 'build-context has no artifact hash'
    try:
        actual = _sha256_file(process_path)
    except OSError as error:
        return 'cannot read simulator binary: %s' % error
    if actual != expected:
        return 'binary mismatch: context=%s sim=%s' % (
            expected[:16], actual[:16])
    return None


def _context_ci_error(ping):
    """Return why a live simulator cannot be driven through sim.step."""
    if not isinstance(ping, dict) or not ping.get('ci'):
        return 'simulator is not in --ci mode; start it with --ci'
    return None


def _context_ping_error(context, ping):
    """Return an identity mismatch between the manifest and live sim.ping."""
    if not isinstance(context, dict) or not isinstance(ping, dict):
        return 'build-context or sim.ping is not an object'
    product = str(context.get('product') or '')
    live_product = str(ping.get('product') or '')
    if not product or product != live_product:
        return 'product mismatch: context=%r sim=%r' % (product, live_product)
    target = str(context.get('target') or '').replace('-', '').lower()
    live_target = str(ping.get('target') or '').replace('-', '').lower()
    if not target or target != live_target:
        return 'target mismatch: context=%r sim=%r' % (target, live_target)
    config_target = context.get('config_target') or 'unknown'
    live_config_target = ping.get('config_target') or 'unknown'
    if (config_target != 'unknown' and live_config_target != 'unknown' and
            config_target != live_config_target):
        return 'config_target mismatch: context=%r sim=%r' % (
            config_target, live_config_target)
    panel = context.get('panel')
    if not isinstance(panel, dict):
        return 'build-context has no panel identity'
    live_panel = ping.get('panel')
    if not isinstance(live_panel, dict):
        live_panel = {'width': ping.get('width'), 'height': ping.get('height')}
    try:
        expected = (int(panel.get('width')), int(panel.get('height')))
        actual = (int(live_panel.get('width')), int(live_panel.get('height')))
    except (TypeError, ValueError):
        return 'panel identity is not numeric'
    if expected != actual:
        return 'panel mismatch: context=%dx%d sim=%dx%d' % (
            expected[0], expected[1], actual[0], actual[1])
    return _context_process_error(context, ping, require_binary=(
        config_target != 'unknown' and live_config_target == 'unknown'))


def _load_build_context(shots, build, explicit=None):
    candidates = []
    if explicit:
        candidates.append(os.path.abspath(
            os.path.expanduser(str(explicit))))
        require_build_artifact = False
    else:
        candidates.append(os.path.join(shots, 'build-context.json'))
        build_context = os.path.join(build, 'build-context.json')
        if os.path.abspath(build_context) != os.path.abspath(candidates[0]):
            candidates.append(build_context)
        require_build_artifact = True
    for context_path in candidates:
        if not os.path.isfile(context_path):
            continue
        try:
            with open(context_path, encoding='utf-8') as handle:
                context = json.load(handle)
            if not build_context_lib.is_sim_build_context(context):
                continue
            artifact = _context_artifact_path(context)
            if artifact is None or not os.path.isfile(artifact):
                continue
            if require_build_artifact:
                expected = os.path.abspath(os.path.join(build, 'microtech_sim'))
                if artifact != expected:
                    continue
            if context.get('artifact_sha256') != _sha256_file(artifact):
                continue
            return context
        except (OSError, ValueError, TypeError):
            continue
    return None


def _merge_reviews(reports):
    def identity(report):
        context = report['build_context']
        if context and context.get('kind') == 'runtime':
            # Each worker observed the same unmanifested binary at its own time.
            return dict(context, generated_at=None)
        return context

    # A worker can fail before its initial ping. Keep the failure and compare
    # the identities of all workers that reached the simulator.
    connected = [report for report in reports if report['viewport'] is not None]
    merged = dict(connected[0] if connected else reports[0])
    for report in connected[1:]:
        if report['viewport'] != merged['viewport']:
            raise ValueError('page workers used different viewports')
        if identity(report) != identity(merged):
            raise ValueError('page workers used different simulator builds')
        if report.get('build_context_error'):
            merged['build_context_error'] = report['build_context_error']
    for key in ('checked', 'snapshots'):
        merged[key] = sum(report[key] for report in reports)
    for key in ('hardware_only', 'failures'):
        merged[key] = [item for report in reports for item in report[key]]
    return merged


def _report_review(args, report):
    checked = report['checked']
    snapshots = report['snapshots']
    failures = report['failures']
    print('ui-review: %d states checked, %d snapshots, %d failures'
          % (checked, snapshots, len(failures)))
    print('  hardware-only=%d' % len(report['hardware_only']))
    for failure in failures:
        print('   -', failure)
    if args.report:
        with open(args.report, 'w') as handle:
            json.dump(dict(report, shots=os.path.abspath(args.shots)), handle, indent=1)
    return 1 if failures or not checked or checked != snapshots else 0


def _run_spec(runner, spec, args, boot):
    ping = runner.call('sim.ping')
    vw, vh = _viewport_from_ping(ping)
    os.makedirs(args.shots, exist_ok=True)

    failures = []
    checked = 0
    snapshots = 0
    hardware_only = []
    explicit_context = getattr(args, 'build_context', None)
    build_context = _load_build_context(args.shots, args.build,
                                        explicit_context)
    if build_context is None and not explicit_context:
        build_context = _runtime_identity(args.build)
    build_context_error = None
    if build_context is None:
        build_context_error = (
            'no current build-time manifest matches the reviewed simulator; '
            'rebuild or omit --build-context to use runtime identity from --build')
    else:
        identity_error = _context_ping_error(build_context, ping)
        if identity_error:
            build_context_error = 'build-context identity: %s' % identity_error
    if build_context_error:
        failures.append('build-context: %s' % build_context_error)
    ci_error = _context_ci_error(ping)
    if ci_error:
        failures.append('driver: %s' % ci_error)
    # Resolve the identity contract before driving pages. Running the whole
    # state matrix first only to report a missing or mismatched manifest hides
    # the real problem behind dozens of secondary driver failures.
    report = {'checked': 0, 'snapshots': 0, 'hardware_only': hardware_only,
              'failures': failures, 'viewport': {'w': vw, 'h': vh},
              'build_context': build_context, 'build_context_error': build_context_error}
    if failures:
        return report
    for page in spec['pages']:
        key = '%s/%s' % (page['app'], page.get('page', 'root'))
        first_state = True
        for state in page.get('states', []):
            if state.get('hardware_only'):
                hardware_only.append(key + '/' + state['name'])
                continue
            # One clean boot per page or fresh state. The identity probe
            # already started the first session. External sessions stay live.
            if boot and (first_state or state.get('fresh')):
                if checked:
                    boot()
                runner.call('sim.sd', {'action': 'fixture'})
            first_state = False
            checked += 1
            name = '%s__%s__%s' % (page['app'], page.get('page', 'root'),
                                   state['name'])
            try:
                want = state.get('expect_visible', [])
                page_id = page.get('page', 'root')
                root_page = page.get('root_page', 'root')
                tree = None
                for seed in state.get('pre_seed', []):
                    runner._step(seed)
                for _ in range(3):
                    # Intra-app page navigation can be dropped after a long
                    # session; hop through the app root first, then the page.
                    runner.call('sim.navigate',
                                {'app': page['app'], 'page': root_page})
                    if page_id != root_page:
                        if state.get('settle_navigation'):
                            runner.call('sim.step', {'ms': 33 * 10})
                        navigation = {'app': page['app'], 'page': page_id}
                        navigation.update(state.get('navigate_args') or {})
                        runner.call('sim.navigate', navigation)
                    runner.call('sim.step', {'ms': 33 * 10})
                    # Seed only after the target page is mounted. A preceding
                    # mount-time service refresh can otherwise replace a newly
                    # installed fixture before the capture observes it.
                    for seed in state.get('seed', []):
                        runner._step(seed)
                    runner.call('sim.step', {'ms': 33 * 30})
                    if state.get('animated'):
                        # Infinite widget animation never reports idle; sample a
                        # stable pair of frames instead of waiting for it.
                        runner.call('sim.step', {'ms': 33 * 2})
                    else:
                        _wait_idle(runner)
                    tree = _review_tree(runner)
                    if not want:
                        break
                    have = ' | '.join(l.get('text', '')
                                      for l in _visible_labels(tree))
                    if all(w in have for w in want):
                        break
                if args.save_trees:
                    tree_path = os.path.join(args.shots, name + '.tree.json')
                    with open(tree_path, 'w', encoding='utf-8') as handle:
                        json.dump(tree, handle, ensure_ascii=False)
                path, folded = _capture_full_page(runner, name, vw, vh,
                                                  not state.get('animated'), tree=tree)
                snapshot = os.path.join(args.shots, os.path.basename(path))
                if os.path.abspath(path) != os.path.abspath(snapshot):
                    shutil.copyfile(path, snapshot)
                snapshots += 1
                for viol in _lint(tree, page, state, vw, vh):
                    failures.append('%s: %s' % (name, viol))
                if folded is not None:
                    print('  %s: %s' % (name, folded))
            except Exception as exc:  # noqa: BLE001
                failures.append('%s: driver error: %s' % (name, exc))

    report.update(checked=checked, snapshots=snapshots)
    return report


if __name__ == '__main__':
    main()
