# No shell-dependent recipes, redirections, quoting of user data, or recursive Make.
# Put target/port/path values in the environment rather than constructing commands.
ifeq ($(OS),Windows_NT)
PYTHON ?= py -3
else
PYTHON ?= python3
endif
export TARGET PORT OUT DUMMY
.DEFAULT_GOAL := help
.PHONY: help setup build ports upload test clean systemview
help setup build ports upload test clean systemview:
	$(PYTHON) tools/firmware.py $@
