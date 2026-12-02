#!/usr/bin/env python3
"""Compile and run Wear Mode's pure logic tests on the host."""

import os
import subprocess
import tempfile


HERE = os.path.dirname(os.path.abspath(__file__))


def test_wear_mode_logic():
    with tempfile.TemporaryDirectory() as work:
        executable = os.path.join(work, "wear_mode_logic_test")
        subprocess.check_call([
            os.environ.get("CC", "cc"),
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            os.path.join(HERE, "wear_mode_logic_test.c"),
            "-o",
            executable,
        ])
        subprocess.check_call([executable])


if __name__ == "__main__":
    test_wear_mode_logic()
    print("wear mode logic: passed")
