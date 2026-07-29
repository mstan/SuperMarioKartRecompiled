#!/usr/bin/env python3
"""Run the SMK soak contract with firmware-free DSP-1 HLE."""

from soak_lle import main


if __name__ == "__main__":
    raise SystemExit(main(default_backend="hle"))
