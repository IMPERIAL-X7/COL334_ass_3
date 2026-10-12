#!/bin/bash
# Builds report.pdf and the submission zip with the structure of §7.1
# (not part of the submission itself).
set -e
cd "$(dirname "$0")"
ZIP=A3_2024CS10300_2024CS10582.zip

# Report: two runs so the contents page and references are filled in.
(cd report && pdflatex -interaction=nonstopmode -halt-on-error main.tex >/dev/null \
           && pdflatex -interaction=nonstopmode -halt-on-error main.tex >/dev/null)
cp report/main.pdf report.pdf
rm -f report/main.aux report/main.log report/main.out report/main.toc

# Zip: only the required files, no binaries.
rm -f "$ZIP"
zip -qr "$ZIP" netcfg client/run-client server/run-server src Makefile README.md report.pdf
unzip -l "$ZIP"
