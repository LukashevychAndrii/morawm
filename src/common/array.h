#pragma once

#include <stdint.h>
#include <stdlib.h>

#define MORA_ARRAY_INITIAL_CAPACITY 8

static inline void* mora_array_reserve(
    void* entries,
    size_t* capacity,
    size_t required,
    size_t element_size
) {
    if (element_size == 0 || required > SIZE_MAX / element_size) {
        return NULL;
    }
    if (required <= *capacity) {
        return entries;
    }

    size_t next = *capacity ? *capacity : MORA_ARRAY_INITIAL_CAPACITY;

    while (next < required) {
        size_t doubled = next * 2;

        if (doubled <= next || doubled > SIZE_MAX / element_size) {
            next = required;
            break;
        }
        next = doubled;
    }

    void* grown = realloc(entries, next * element_size);

    if (grown) {
        *capacity = next;
    }
    return grown;
}
