# Fast 1-command recipes for bof3-enhanced and minimal bof3-classic.
set shell := ["bash", "-euo", "pipefail", "-c"]

default: help

help:
    @just --list

dev *args:
    make dev {{ args }}

test-dev *args:
    make test-dev {{ args }}

classic *args:
    make classic {{ args }}

test-classic *args:
    make test-classic {{ args }}

check-boundaries:
    ripwire . --arch=arch_rules.txt
    python3 tools/ast-grep/check_boundaries.py --structure

check: test-classic test-dev check-boundaries
