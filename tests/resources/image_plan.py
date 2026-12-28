"""Resolve product image records using the firmware and simulator's CMake code."""

from dataclasses import dataclass
from functools import lru_cache
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = r"""
cmake_minimum_required(VERSION 3.22)
include(products/products.cmake)
include(layers/bsp/boards.cmake)
include(cmake/mt_image_sizes.cmake)
include("products/${product}/product.cmake")
mt_resolve_board("" "${MT_PRODUCT_BOARD}")
mt_resolve_product("${MT_PRODUCT_BOARD}" "${product}")
mt_product_expand_apps()
include(layers/apps/resource_manifest.cmake)
include(layers/app_manager/app_theme/resource_manifest.cmake)
set(MT_APP_RESOURCE_RECORDS ${MICROTECH_APP_RESOURCE_RECORDS} ${MICROTECH_THEME_RESOURCE_RECORDS})
mt_resolve_image_records(records)
list(JOIN records "\n" lines)
file(WRITE "${output}" "${MT_PRODUCT_PANEL_WIDTH} ${MT_PRODUCT_PANEL_HEIGHT}\n${lines}\n")
"""


@dataclass(frozen=True)
class Export:
    source: Path
    name: str
    semantic: str
    width: int
    height: int
    format: str
    mode: str
    canvas_height: int
    top: int
    canvas_width: int = 0
    left: int = 0
    mirror: int = 0

    @property
    def size(self):
        return self.width, self.height


@lru_cache(maxsize=None)
def product_plan(product):
    with tempfile.TemporaryDirectory() as temp:
        script = Path(temp) / "plan.cmake"
        script.write_text(SCRIPT, encoding="utf-8")
        output = Path(temp) / "exports.txt"
        subprocess.run(["cmake", f"-Dproduct={product}", f"-Doutput={output}",
                        "-P", str(script)], cwd=ROOT, check=True)
        panel, *records = output.read_text(encoding="utf-8").splitlines()
    exports = []
    for record in records:
        src, name, key, w, h, kind, fmt, mode, *region = record.split("|")
        if kind == "SVG":
            exports.append(Export(Path(src), name, key, int(w), int(h), fmt, mode, *map(int, region)))
    return tuple(map(int, panel.split())), exports
