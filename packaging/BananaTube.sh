#!/bin/bash
# BananaTube on BananaOS's Ports shelf: copy/extract this zip into roms/ports so you get BananaTube.sh and the
# BananaTube folder beside it. The launcher is BananaTube/launch.sh.
exec "$(cd "$(dirname "$0")" && pwd)/BananaTube/launch.sh" "$@"
