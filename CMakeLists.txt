cmake_minimum_required(VERSION 3.31)
project(hddst C)

set(CMAKE_C_STANDARD 11)

add_compile_options(-Wall)

include_directories(lib)

add_executable(hddst main.c
        lib/blkvec.c
        lib/blkvec.h
        lib/randwalk.c
        lib/randwalk.h
        lib/hash.c
        lib/hash.h
        lib/timespec.c
        lib/timespec.h
        lib/walk_patterns.c
        lib/walk_patterns.h
)
add_executable(feistel_test lib/feistel_test.c
        lib/randwalk.c
)
add_executable(feistel_test_single lib/feistel_test_single.c
        lib/randwalk.c
)
add_executable(hash_test lib/hash_test.c
        lib/hash.c
)
add_executable(walk_patterns_test lib/walk_pattern_test.c
        lib/walk_patterns.c
        lib/randwalk.c
)
add_executable(ts4-conv ts4-conv.c)
