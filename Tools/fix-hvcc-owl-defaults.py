#!/usr/bin/env python3
"""Lets hvcc's OWL generator (c2owl, hvcc 0.17.3) build patches that name their parameters the
classic way, `[r Channel-A]` (no `@owl` attributes).

c2owl gives such a receiver min 0, max 1 and no default (None), but its templates compute
`(defvalue-minvalue)/(maxvalue-minvalue)` unconditionally, so hvcc stops with
"c2owl: unsupported operand type(s) for -: 'NoneType' and 'int'" and the patch does not build.
OwlProgram's own templates (Tools/Heavy_owl_constants.tpl.h and HeavyPatch.tpl.hpp, before the move to
hvcc's generator) guarded both with `{% if defvalue != None %}`; this restores that guard: no
HV_DEFAULT_CHANNEL_<X> and no setParameterValue() for a parameter without a default, as before.

Run with the Python that has hvcc installed (the Dockerfile uses hvcc's pipx venv). Idempotent;
fails if the templates are not the expected ones.
"""
import pathlib
import sys

import hvcc.generators.c2owl as c2owl

templates = pathlib.Path(c2owl.__file__).parent / "templates"

EDITS = {
    "HeavyOwlConstants.h": [
        ("{{defvalue}} {{(defvalue-minvalue)/(maxvalue-minvalue)}}\n",
         "{{defvalue}}{% if defvalue != None %} {{(defvalue-minvalue)/(maxvalue-minvalue)}}{% endif %}\n"),
        ("#define HV_DEFAULT_CHANNEL_{{param}} {{(defvalue-minvalue)/(maxvalue-minvalue)}}\n",
         "{% if defvalue != None %}\n"
         "#define HV_DEFAULT_CHANNEL_{{param}} {{(defvalue-minvalue)/(maxvalue-minvalue)}}\n"
         "{% endif %}\n"),
    ],
    "HeavyOwl.hpp": [
        ("    setParameterValue(PARAMETER_{{param}}, HV_DEFAULT_CHANNEL_{{param}});\n",
         "    {% if defvalue != None %}\n"
         "    setParameterValue(PARAMETER_{{param}}, HV_DEFAULT_CHANNEL_{{param}});\n"
         "    {% endif %}\n"),
    ],
}

for name, edits in EDITS.items():
    path = templates / name
    text = path.read_text()
    for old, new in edits:
        if new in text:
            continue
        if text.count(old) != 1:
            sys.exit(f"fix-hvcc-owl-defaults: {path} does not have the expected line: {old!r}")
        text = text.replace(old, new)
    path.write_text(text)
    print(f"fix-hvcc-owl-defaults: {path}")
