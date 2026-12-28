#!/usr/bin/env bash
# This script runs all debug tests including vulnerable
# examples of code that should crash
$(echo '' > test_output.txt)

tests=("tests" "big_tests" "big_zone_chunksz" "zone_retirement" "strdup_test" "interfaces_test" "thread_tests" "thread_exit_test" "zone_lock_test" "pool_test"
       "rand_freelist" "aligned_alloc_test" "zone_internals_test" "size_class_test" "pointer_map_test" "zone_purge_test" "calloc_test" "big_zone_reuse_test" "printf_test" "cpu_pin_free_test")
failure=0
succeeded=0
start=$SECONDS

$(ulimit -c 0)

export LD_LIBRARY_PATH=build/

for t in "${tests[@]}"; do
    echo -n "Running $t test"
    echo "Running $t test" >> test_output.txt 2>&1
    $(build/$t >> test_output.txt 2>&1)
    ret=$?

    if [ $ret -ne 0 ]; then
        echo "... Failed"
        echo "... Failed" >> test_output.txt 2>&1
        failure=$((failure+1))
    else
        echo "... Succeeded"
        echo "... Succeeded" >> test_output.txt 2>&1
        succeeded=$((succeeded+1))
    fi
done

fail_tests=("double_free" "big_double_free" "heap_overflow" "heap_underflow"
            "leaks_test" "wild_free" "unaligned_free" "incorrect_chunk_size_multiple"
            "big_canary_test" "zero_alloc" "sized_free")

for t in "${fail_tests[@]}"; do
    echo -n "Running $t test"
    echo "Running $t test" >> test_output.txt 2>&1
    $(build/$t >> test_output.txt 2>&1)
    ret=$?

    if [ $ret -ne 0 ]; then
        echo "... Succeeded"
        echo "... Succeeded" >> test_output.txt 2>&1
        succeeded=$((succeeded+1))
    else
        echo "... Failed"
        echo "... Failed" >> test_output.txt 2>&1
        failure=$((failure+1))
    fi
done

echo "$succeeded Tests passed"
echo "$failure Tests failed"
echo "Total runtime: $((SECONDS - start))s"

unset LD_LIBRARY_PATH
unset LD_PRELOAD

if [ $failure -ne 0 ]; then
    cat test_output.txt
    exit -1
else
    exit 0
fi
