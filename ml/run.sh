#!/bin/sh
# full pipeline after data/download.py, data/fetch_fsd50k.py and data/prep.py
PY=${PY:-C:/Users/Administrator/bca182-tools/venv-ml/Scripts/python.exe}
cd "$(dirname "$0")" || exit 1
"$PY" -X utf8 -W ignore train.py pool "${1:-40000}" || exit 1
for m in ${2:-m s l mlp lr}; do "$PY" -W ignore train.py fit $m 0 "${3:-14}"; done
