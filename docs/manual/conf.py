# Configuration file for the Sphinx documentation builder.
# VisionRT 离线用户手册配置

project = "VisionRT"
copyright = "VisionRT"
author = "VisionRT Team"

extensions = [
    "myst_parser",
]

myst_enable_extensions = [
    "colon_fence",
    "deflist",
    "fieldlist",
]
myst_heading_anchors = 3

source_suffix = {
    ".md": "markdown",
}

language = "zh_CN"
html_search_language = "zh"

html_theme = "furo"
html_title = "VisionRT 说明文档"
html_copy_source = False
html_show_sourcelink = False
html_show_search_summary = False

html_theme_options = {
    "light_css_variables": {
        "color-brand-primary": "#0F6CBD",
        "color-brand-content": "#0F6CBD",
        "color-admonition-title--note": "#0F6CBD",
        "color-admonition-title-background--note": "#EFF6FC",
        "font-stack": '"Microsoft YaHei UI", "Microsoft YaHei", -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif',
        "font-stack--monospace": '"Cascadia Code", "Consolas", "Courier New", monospace',
    },
    "dark_css_variables": {
        "color-brand-primary": "#5CB8FF",
        "color-brand-content": "#5CB8FF",
        "font-stack": '"Microsoft YaHei UI", "Microsoft YaHei", -apple-system, BlinkMacSystemFont, "Segoe UI", sans-serif',
        "font-stack--monospace": '"Cascadia Code", "Consolas", "Courier New", monospace',
    },
}

html_static_path = ["_static"]
html_js_files = ["chinese_search.js"]
html_css_files = ["custom.css"]
