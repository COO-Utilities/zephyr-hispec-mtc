"""Sphinx configuration for the HISPEC MTC firmware documentation."""

project = "HISPEC MTC"
author = "Caltech Optical Observatories"

extensions = [
    "myst_parser",
    "sphinxcontrib.mermaid",
]

source_suffix = {".md": "markdown"}
myst_fence_as_directive = ["mermaid"]
mermaid_output_format = "raw"
myst_heading_anchors = 3

master_doc = "index"
exclude_patterns = ["_build"]

html_theme = "shibuya"
html_title = "HISPEC MTC"
