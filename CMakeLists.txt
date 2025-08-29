cmake_minimum_required(VERSION 3.31)
project(hddst C)

set(CMAKE_C_STANDARD 11)

add_compile_options(-Wall)

add_executable(hddst main.c
        blkvec.c
        blkvec.h
        randwalk.c
        randwalk.h
        hash.c
        hash.h
        timespec.c
        timespec.h
        walk_patterns.c
        walk_patterns.h
)
add_executable(feistel_test feistel_test.c
        randwalk.c
)
add_executable(feistel_test_single feistel_test_single.c
        randwalk.c
)
add_executable(hash_test hash_test.c
        hash.c
)
add_executable(walk_patterns_test walk_pattern_test.c
        walk_patterns.c
        randwalk.c
)
add_executable(ts4-conv ts4-conv.c)
