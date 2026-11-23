#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."

bin="build/tests/test_shim_thread_stack"
mkdir -p "$(dirname "$bin")"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Isrc/host \
  tests/host/test_shim_thread_stack.c -o "$bin" -lpthread
"$bin"

# It must run before the constructor's first thread can exist.
first=$(awk '/^static void shim_spi_init\(void\)/{f=1;next} f&&/shim_cap_default_thread_stack|schwung_trace_init|pthread_create/{print;exit}' src/schwung_shim.c)
case "$first" in
  *shim_cap_default_thread_stack*) echo "  ok: the stack default is set first" ;;
  *) echo "  FAIL: the constructor does something else first: $first" >&2; exit 1 ;;
esac
