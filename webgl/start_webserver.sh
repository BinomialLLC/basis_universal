#!/usr/bin/env bash
cd "$(dirname "${BASH_SOURCE[0]}")" || exit 1

#python3 -m http.server 8000

exec python3 webserver_cross_origin.py "$@"
