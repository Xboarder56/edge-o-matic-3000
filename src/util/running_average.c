#include "util/running_average.h"
#include <stdlib.h>

void running_average_init(running_average_t** ra, size_t window_size) {
    if (ra == NULL) return;
    *ra = NULL;
    if (window_size == 0) return;

    // calloc: the sum, index and every buffer slot must start at zero for the average to be right.
    running_average_t* init = (running_average_t*)calloc(1, sizeof(running_average_t));
    if (init == NULL) return;

    init->buffer = (uint16_t*)calloc(window_size, sizeof(uint16_t));
    if (init->buffer == NULL) {
        free(init);
        return;
    }

    init->window = window_size;
    *ra = init;
}

void running_average_add_value(running_average_t* ra, uint16_t value) {
    if (ra == NULL || ra->buffer == NULL)
        return;

    ra->sum -= ra->buffer[ra->index];
    ra->buffer[ra->index] = value;
    ra->sum = ra->sum + value;
    ra->index = (ra->index + 1) % ra->window;
    ra->averaged = ra->sum / ra->window;
}

uint16_t running_avergae_get_average(running_average_t* ra) {
    if (ra == NULL)
        return 0;

    return ra->averaged;
}

void running_average_dispose(running_average_t* ra) {
    if (ra == NULL)
        return;

    free(ra->buffer);
    free(ra);
}