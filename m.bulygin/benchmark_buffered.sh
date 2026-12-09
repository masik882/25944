#!/bin/sh
exec sh "$(dirname "$0")/benchmark.sh" --buffered "$@"
