load("//examples:example_build.bzl", "roo_windows_example")

roo_windows_example(
    name = "maintenance_date",
    sketch = "maintenance_date.ino",
    deps = ["@roo_testing//roo_testing/devices/display/ili9486:spi"],
)

roo_windows_example(
    name = "maintenance_date_compact",
    sketch = "maintenance_date.ino",
    defines = ["ROO_MAINTENANCE_DATE_COMPACT_DISPLAY"],
)
