#!/usr/bin/env python3
"""Compile and run the Social Battery's pure logic tests on the host."""

import os
import subprocess
import tempfile


HERE = os.path.dirname(os.path.abspath(__file__))


def test_social_battery_logic():
    with tempfile.TemporaryDirectory() as work:
        executable = os.path.join(work, "social_battery_logic_test")
        subprocess.check_call([
            os.environ.get("CC", "cc"),
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            os.path.join(HERE, "social_battery_logic_test.c"),
            "-o",
            executable,
        ])
        subprocess.check_call([executable])


if __name__ == "__main__":
    test_social_battery_logic()
    print("social battery logic: passed")
