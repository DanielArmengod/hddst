cmake_minimum_required(VERSION 3.31)
project(untitled C)

set(CMAKE_C_STANDARD 11)

add_executable(untitled main.c
        blkvec.c
        blkvec.h
        randwalk.c
        randwalk.h
)
add_executable(feistel_test feistel_test.c
        randwalk.c
)

add_executable(feistel_test_single feistel_test_single.c
        randwalk.c
)
