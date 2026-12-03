#!/bin/bash
# Run from the fixture directory in the disposable Arch guest.
set -euo pipefail
./systemd-compat-probe
journalctl --boot --dmesg --lines=1 --output=export --no-pager |
    grep -Fx '_TRANSPORT=kernel'
