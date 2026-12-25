#!/bin/sh
# Same demo for Linux / macOS / Git-Bash.  Run from the project root after `make`.
set -e
rm -rf demo_out demo.hz
./huffzip analyze samples/sample_text.txt
./huffzip add demo.hz samples
./huffzip list demo.hz
./huffzip test demo.hz
./huffzip extract demo.hz -o demo_out
cmp samples/sample_text.txt demo_out/samples/sample_text.txt && echo "identical after round trip"
