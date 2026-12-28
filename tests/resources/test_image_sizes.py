"""Check the actual panel-aware image plan before staging and packing."""

import unittest

from image_plan import product_plan


class ImagePlanTest(unittest.TestCase):
    def test_selected_panel_and_product_assets(self):
        for product, expected, included, excluded in (
            ("s3_reference", (368, 448), "level__icon", "camera__icon"),
            ("p4_reference", (320, 480), "camera__icon", "level__icon"),
            ("minimal", (368, 448), "settings__icon", "weather_app"),
        ):
            with self.subTest(product=product):
                panel, exports = product_plan(product)
                self.assertEqual(panel, expected)
                names = {item.name for item in exports}
                self.assertEqual(len(names), len(exports))
                self.assertEqual(len({item.semantic for item in exports}), len(exports))
                self.assertIn(included + ".png", names)
                self.assertFalse(any(name.startswith(excluded) for name in names))
                for item in exports:
                    self.assertTrue(item.source.is_file(), item.source)
                    self.assertGreater(min(item.size), 0, item.name)
                    self.assertIn(item.format, ("RGB565", "RGB565A8"))
                    pixel_bytes = 2 if item.format == "RGB565" else 3
                    self.assertLessEqual(12 + pixel_bytes * item.width * item.height, 65536, item.name)

    def test_native_sizes_by_policy(self):
        for product, launcher, row, shortcut, glyph, weather, charging, band, ridge in (
            ("s3_reference", 72, 42, 52, 28, (40, 32), 96, 52, 40),
            ("p4_reference", 63, 37, 45, 24, (35, 28), 83, 45, 35),
        ):
            with self.subTest(product=product):
                (width, _), images = product_plan(product)
                sizes = {item.name: item.size for item in images}
                for name, edge in (
                    ("home__icon", launcher), ("home__icon_s42", row),
                    ("home__icon_s52", shortcut), ("ui_close", glyph),
                    ("weather_clear_day_40", weather[0]), ("weather_clear_day_32", weather[1]),
                    ("charging", charging),
                ):
                    self.assertEqual(sizes[name + ".png"], (edge, edge), name)
                self.assertEqual(sizes["home__day.png"], (width, band))
                self.assertEqual(sizes["home__night.png"], (width, band))
                self.assertEqual(sizes["flybirds__ridge.png"], (width, ridge))
                for sprite in ("glide", "lift"):
                    self.assertEqual(sizes[f"flybirds__{sprite}.png"], (30, 24))

    def test_complete_background_strips_and_preview(self):
        for product, card in (("s3_reference", (188, 230)), ("p4_reference", (174, 262))):
            panel, images = product_plan(product)
            for scene in ("tank", "lighthouse"):
                for suffix, (width, height) in (("", panel), ("_card", card)):
                    stem = f"home__{scene}{suffix}"
                    with self.subTest(product=product, scene=stem):
                        top = 0
                        strips = [item for item in images if item.name == stem + ".png"
                                  or item.name.startswith(stem + "_part")]
                        for part, strip in enumerate(strips):
                            key = "APP_IMAGE_" + stem.replace("__", "_").upper()
                            if part:
                                key = f"APP_MANAGER_IMAGE_VARIANT({key}, {part}U)"
                            self.assertEqual(strip.semantic, key)
                            self.assertEqual(strip.mode, "cover")
                            self.assertEqual(strip.format, "RGB565")
                            self.assertEqual((strip.width, strip.canvas_height), (width, height))
                            self.assertEqual(strip.top, top)
                            top += strip.height
                        self.assertEqual(top, height)

    def test_native_fish_sections_cover_the_atlas_in_both_directions(self):
        _, images = product_plan("s3_reference")
        parts = {item.name: item for item in images if item.source.name == "fish.svg"}
        self.assertEqual(len(parts), 32)
        for card, unit in enumerate((4, 2)):
            for mirror in range(2):
                left = 0
                for index in range(4):
                    for part, tail, width in (("tail", 1, 5), ("body", 0, 17)):
                        name = f"home__fish_{index}_{card}_{mirror}_{part}.png"
                        with self.subTest(part=name):
                            image = parts[name]
                            self.assertEqual(image.semantic,
                                             f"APP_IMAGE_HOME_FISH_PART({index}U, {card}U, {mirror}U, {tail}U)")
                            self.assertEqual(image.size, (width * unit, 18 * unit))
                            self.assertEqual(image.mirror, mirror)
                            self.assertEqual(image.left, left)
                            self.assertEqual(image.canvas_width, 88 * unit)
                            left += image.width
                self.assertEqual(left, 88 * unit)


if __name__ == "__main__":
    unittest.main()
