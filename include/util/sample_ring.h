#ifndef __util__sample_ring_h
#define __util__sample_ring_h

#ifdef __cplusplus
extern "C" {
#endif

#include "util/recording_csv.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/**
 * The rows of an SD-card recording on their way from the control task (the one producer) to the
 * recording's writer task (the one consumer). Single-producer, single-consumer, no lock: each side
 * writes only its own index, with release/acquire ordering so that a row is complete before the
 * other side sees it. Kept apart from data_logger.c so that it has no device dependencies and is
 * covered by the native tests (test/test_native/test_sample_ring.c).
 *
 * A full ring takes no new row: the row is dropped and counted, and the producer keeps its markers
 * for the next row (data_logger.c), so marks and events are never lost, only moved one row later.
 */
typedef struct {
    recording_sample_t* rows;
    uint32_t mask;    // capacity - 1; the capacity is a power of two
    uint32_t head;    // rows pushed; written by the producer only
    uint32_t tail;    // rows taken; written by the consumer only
    uint32_t dropped; // rows the producer could not push; written by the producer only
} sample_ring_t;

/** `capacity` must be a power of two. Returns false otherwise. */
bool sample_ring_init(sample_ring_t* ring, recording_sample_t* rows, uint32_t capacity);

/** Producer. False (and one more dropped row) if the ring is full. */
bool sample_ring_push(sample_ring_t* ring, const recording_sample_t* row);

/** Consumer. False if the ring is empty. */
bool sample_ring_pop(sample_ring_t* ring, recording_sample_t* row);

/** Rows dropped so far. Safe from any task. */
uint32_t sample_ring_dropped(const sample_ring_t* ring);

/**
 * Consumer: take every row in the ring and write it to `file` as CSV rows, in order. After a
 * write error (`*ok` false, or set false here) rows are still taken but no longer written, so the
 * producer never sees a full ring because of a broken card. Returns the number of rows taken.
 */
uint32_t sample_ring_write_csv(sample_ring_t* ring, FILE* file, bool* ok);

#ifdef __cplusplus
}
#endif

#endif
