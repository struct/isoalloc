#!/usr/bin/env bash
# Runs the programs in tests/preload with IsoAlloc inserted
# into them the way a user would, LD_PRELOAD on Linux and
# DYLD_INSERT_LIBRARIES on macOS. The programs do not link
# the library. Usage: run_preload_tests.sh <path to library> [library CFLAGS]
# When the flags contain THREAD_SUPPORT=0 the multi threaded
# tests are skipped, a library built that way is only meant
# for single threaded programs
lib="${1:-build/libisoalloc.so}"
lib_flags="${2:-}"
build_dir="$(dirname "$lib")"

if [ ! -f "$lib" ]; then
    echo "No library at $lib"
    exit 1
fi

case "$(uname)" in
    Darwin) var=DYLD_INSERT_LIBRARIES; lib="$(cd "$build_dir" && pwd)/$(basename "$lib")" ;;
    *) var=LD_PRELOAD ;;
esac

# macOS has no timeout(1). A test that hangs is a failure,
# which is the whole point of the fork test
run_with_timeout() {
    local secs=$1
    shift
    env "$var=$lib" "$@" &
    local pid=$!
    # The killer closes stdout and stderr, otherwise the output
    # capture in the caller waits for the full timeout
    ( sleep "$secs"; kill -9 "$pid" 2>/dev/null ) >/dev/null 2>&1 &
    local killer=$!
    wait "$pid"
    local rc=$?
    pkill -P "$killer" 2>/dev/null
    kill "$killer" 2>/dev/null
    wait "$killer" 2>/dev/null
    return $rc
}

tests=("preload_interpose_check" "preload_libc_semantics" "preload_foreign_ptr" "preload_cpp_hooks" "preload_exit_order" "preload_thread_churn" "preload_fork_safety")

case "$lib_flags" in
    *THREAD_SUPPORT=0*)
        echo "Library built without THREAD_SUPPORT, skipping the multi threaded tests"
        export ISO_PRELOAD_NO_THREADS=1
        tests=("preload_interpose_check" "preload_libc_semantics" "preload_foreign_ptr" "preload_cpp_hooks" "preload_exit_order")
        ;;
esac
failure=0
succeeded=0

echo "Running preload tests with $var=$lib"

for t in "${tests[@]}"; do
    echo -n "Running $t"
    out=$(run_with_timeout 120 "$build_dir/$t" 2>&1)
    ret=$?

    if [ $ret -ne 0 ]; then
        echo "... Failed (exit $ret)"
        echo "$out" | tail -20
        failure=$((failure+1))
    else
        echo "... Succeeded"
        succeeded=$((succeeded+1))
    fi
done

# gnulib based tools treat a NULL from realloc(NULL, 0) as out of
# memory and exit with "memory exhausted". macOS strips the
# insert variable from its own binaries so this only says
# something elsewhere
if [ "$(uname)" != "Darwin" ]; then
    for tool in "grep -c root /etc/passwd" "sed -n s/root/x/p /etc/passwd" "sort /etc/passwd" "ls -la /"; do
        echo -n "Running $tool"
        out=$(run_with_timeout 60 $tool 2>&1 >/dev/null)
        ret=$?

        if [ $ret -ne 0 ]; then
            echo "... Failed (exit $ret)"
            echo "$out" | tail -5
            failure=$((failure+1))
        else
            echo "... Succeeded"
            succeeded=$((succeeded+1))
        fi
    done
fi

echo "Preload tests: $succeeded succeeded, $failure failed"

if [ $failure -ne 0 ]; then
    exit 1
fi
