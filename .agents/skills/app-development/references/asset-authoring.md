# App images

Trace the asset to every drawing window. Compare the smallest visible
crop and optical margin with the SVG viewBox. Where one drawing serves
different export sizes, register distinct outputs from the same source.
Use the [Apps resource contract](../../../../layers/apps/README.md) and
the owning manifest for IDs, formats and attribution.

Keep internal colour relationships in artwork. Choose runtime recolouring
for glyphs that carry a shared action or state. Inspect raster edges,
cropping and the missing-descriptor fallback at actual size.

Match verification to the consumer. [Icon fit](../../../../tests/resources/test_icon_fit.py)
covers registered icon windows. [Weather assets](../../../../tests/resources/test_weather_assets.py)
checks that collection. For other artwork verify the owning resource
records and inspect rendered consumers with `ui-review`.
