#!/bin/sh
set -eu
src=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
exec bash "$src/tests/build/app-package-fixture.sh" reliefcapture
