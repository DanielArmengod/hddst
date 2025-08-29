#ifndef UNTITLED_BLKVEC_H
#define UNTITLED_BLKVEC_H
#include <stddef.h>

#define MAX_BAD_BLOCKS 100000

typedef struct {
	size_t *data;
	size_t size;
	size_t capacity;
} blk_arr_t;

blk_arr_t blk_array_init();

void push_blk(blk_arr_t *arr, size_t blk);

void print_failures(blk_arr_t *failed_blk_list, blk_arr_t *errnos_list);

#endif //UNTITLED_BLKVEC_H