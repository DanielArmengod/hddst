#include "blkvec.h"

#include <assert.h>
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

/* `errnos` can be NULL in which case only the blocks in `failed_blk_list` are printed 1 per line.
 * If `errnos` is not NULL then each line prints the block from `failed_blk_list`, a comma, and the associated `errno`.
 */
void print_failures(blk_arr_t *failed_blk_list, blk_arr_t *errnos) {
	// SIZE_MAX is 20 decimal digits maximum, +1 for the \n + 1 for the \0 at the very end
	char *errors_buf;
	size_t errors_buf_size;
	if (!errnos) {
		errors_buf_size = 21*failed_blk_list->size + 1;
		errors_buf = (char*) malloc(errors_buf_size);
	}
	else {
		errors_buf_size = 42*failed_blk_list->size + 1;
		errors_buf = (char*) malloc(errors_buf_size);
		assert(failed_blk_list->size == errnos->size);
	}
	size_t remaining = errors_buf_size;
	char *_cur = errors_buf;
	for (int i = 0; i < failed_blk_list->size; ++i) {
		int _r;
		if (!errnos)
			_r = snprintf(_cur, remaining, "%zu\n", failed_blk_list->data[i]);
		else
			_r = snprintf(_cur, remaining, "%zu,%zu\n", failed_blk_list->data[i], errnos->data[i]);
		_cur += _r;
		remaining -= _r;
		// TODO: Check that the substraction can be performed without underflowing.
	}
	remaining = _cur - errors_buf;
	_cur = errors_buf;
	while (remaining > 0) {
		size_t _r = fwrite(_cur, 1, remaining, stdout);
		if (_r > 0) {
			remaining -= _r;
		} else {
			warn("fwrite failed, cannot dump list of bad blocks");
			return;
		}
	}
}