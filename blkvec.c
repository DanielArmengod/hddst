#include "blkvec.h"

#include <stdlib.h>
#include <err.h>
#include <stdio.h>


blk_arr_t blk_array_init() {
	const size_t DEFAULT_CAP = 512;
	void *data = calloc(DEFAULT_CAP, sizeof(size_t));
	blk_arr_t retval = {
		.data = data,
		.size = 0,
		.capacity = DEFAULT_CAP,
	};
	return retval;
}

void push_blk(blk_arr_t *arr, size_t blk) {
	/* If the disk has more than MAX_BAD_BLOCKS bad blocks we just don't care any more */
	if (arr->size >= MAX_BAD_BLOCKS)
		return;
	if (arr->size == arr->capacity) {
		arr->data = reallocarray(arr->data, arr->capacity*2, sizeof(size_t));
		arr->capacity *= 2;
	}
	arr->data[arr->size] = blk;
	arr->size += 1;
}

void print_failures(blk_arr_t *failures) {
	// SIZE_MAX is 20 decimal digits maximum, +1 for the \n + 1 for the \0 at the very end
	char *errors_buf = (char*) malloc(21*failures->size + 1);
	size_t remaining = 21*failures->size + 1;
	char *_cur = errors_buf;
	for (int i = 0; i < failures->size; ++i) {
		int _r = snprintf(_cur, remaining, "%zu\n", failures->data[i]);
		_cur += _r;
		remaining -= _r;
		// TODO: Check that the substraction can be performed without underflowing.
	}
	printf("List of failed blocks:\n");
	remaining = _cur - errors_buf;
	_cur = errors_buf;
	while (remaining > 0) {
		size_t _r = fwrite(_cur, 1, remaining, stdout);
		if (_r > 0) {
			remaining -= _r;
		} else {
			warn("fwrite failed, errno may be set");
			return;
		}
	}
}