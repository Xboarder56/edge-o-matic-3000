/**
 * Bluetooth connection bookkeeping (src/util/ble_links.c). The tests play bluetooth_manager.c and
 * the plugin task: they feed the events in every order that matters and check that "something is
 * connected" always ends at nothing, and that each peer is freed exactly once.
 */
#include "../../src/util/ble_links.c"

#include <unity.h>

static ble_links_t l;
static int peer_a, peer_b, peer_c; // stand-ins for peer_t; only their addresses are used

// What the tests' "plugin task" has queued for release, and what has been freed.
static void* queued[BLE_LINKS_MAX];
static size_t queued_count;
static void* freed[BLE_LINKS_MAX + 4];
static size_t freed_count;

static void reset(void) {
    l = (ble_links_t){ 0 };
    queued_count = 0;
    freed_count = 0;
}

static void free_peer(void* peer) {
    if (peer == NULL) return;
    for (size_t i = 0; i < freed_count; i++) TEST_ASSERT_NOT_EQUAL_MESSAGE(freed[i], peer, "freed twice");
    freed[freed_count++] = peer;
}

static bool was_freed(void* peer) {
    for (size_t i = 0; i < freed_count; i++) {
        if (freed[i] == peer) return true;
    }
    return false;
}

// GAP handler, CONNECT.
static ble_links_connect_t connect_event(void* peer, bool up, uint16_t handle) {
    void* stale = NULL;
    ble_links_connect_t outcome = ble_links_on_connect(&l, peer, up, handle, &stale);
    if (outcome != BLE_LINKS_STALE_FAILED) TEST_ASSERT_NULL(stale);
    free_peer(stale);
    return outcome;
}

// GAP handler, DISCONNECT.
static void disconnect_event(void* peer, uint16_t handle) {
    if (ble_links_on_disconnect(&l, handle, peer)) queued[queued_count++] = peer;
}

// Plugin task: free everything queued.
static void plugin_task_releases(void) {
    for (size_t i = 0; i < queued_count; i++) {
        free_peer(queued[i]);
        ble_links_released(&l);
    }
    queued_count = 0;
}

// bluetooth_manager_deinit() after nimble_port_stop().
static void stack_stopped(void) {
    void* peers[BLE_LINKS_MAX];
    void* abandoned = NULL;
    size_t n = ble_links_stopped(&l, peers, &abandoned);
    for (size_t i = 0; i < n; i++) queued[queued_count++] = peers[i];
    free_peer(abandoned);
}

void test_bl_normal_connection_counts_until_released(void) {
    reset();
    TEST_ASSERT_FALSE(ble_links_any(&l));

    ble_links_attempt_begin(&l, &peer_a);
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));
    TEST_ASSERT_EQUAL(BLE_LINKS_CURRENT_UP, connect_event(&peer_a, true, 3));
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));

    uint16_t handles[BLE_LINKS_MAX];
    TEST_ASSERT_EQUAL_UINT(1, ble_links_handles(&l, handles));
    TEST_ASSERT_EQUAL_UINT16(3, handles[0]);

    // Down, but the plugin task has not freed it yet: still counted, no link to terminate.
    disconnect_event(&peer_a, 3);
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));
    TEST_ASSERT_EQUAL_UINT(0, ble_links_handles(&l, handles));

    plugin_task_releases();
    TEST_ASSERT_FALSE(ble_links_any(&l));
    TEST_ASSERT_TRUE(was_freed(&peer_a));
}

void test_bl_failed_attempts_leave_nothing(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    ble_links_attempt_failed(&l); // the stack refused to start it
    TEST_ASSERT_FALSE(ble_links_any(&l));

    ble_links_attempt_begin(&l, &peer_a);
    TEST_ASSERT_EQUAL(BLE_LINKS_CURRENT_FAILED, connect_event(&peer_a, false, 0));
    TEST_ASSERT_FALSE(ble_links_any(&l));
    // The caller still has the peer and frees it itself.
    TEST_ASSERT_EQUAL_UINT(0, freed_count);
}

void test_bl_given_up_then_late_error_frees_the_peer(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    TEST_ASSERT_TRUE(ble_links_attempt_give_up(&l));
    TEST_ASSERT_FALSE(ble_links_any(&l));

    TEST_ASSERT_EQUAL(BLE_LINKS_STALE_FAILED, connect_event(&peer_a, false, 0));
    TEST_ASSERT_TRUE(was_freed(&peer_a));
    TEST_ASSERT_FALSE(ble_links_any(&l));

    // Nothing is left to free when Bluetooth stops later.
    stack_stopped();
    TEST_ASSERT_EQUAL_UINT(1, freed_count);
}

void test_bl_given_up_then_late_link_is_counted_until_released(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    TEST_ASSERT_TRUE(ble_links_attempt_give_up(&l));

    TEST_ASSERT_EQUAL(BLE_LINKS_STALE_UP, connect_event(&peer_a, true, 5));
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));

    disconnect_event(&peer_a, 5);
    plugin_task_releases();
    TEST_ASSERT_FALSE(ble_links_any(&l));
    TEST_ASSERT_TRUE(was_freed(&peer_a));

    stack_stopped(); // must not free it again (free_peer checks)
    TEST_ASSERT_EQUAL_UINT(1, freed_count);
}

void test_bl_given_up_without_any_result_is_freed_at_stop(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    TEST_ASSERT_TRUE(ble_links_attempt_give_up(&l));
    TEST_ASSERT_EQUAL_UINT(0, freed_count);

    stack_stopped();
    TEST_ASSERT_TRUE(was_freed(&peer_a));
    TEST_ASSERT_FALSE(ble_links_any(&l));
}

void test_bl_result_just_before_giving_up_wins(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    TEST_ASSERT_EQUAL(BLE_LINKS_CURRENT_UP, connect_event(&peer_a, true, 1));
    // The waiting caller timed out at the same moment: it must not abandon a link that is up.
    TEST_ASSERT_FALSE(ble_links_attempt_give_up(&l));
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));
    TEST_ASSERT_NULL(l.abandoned_peer);
}

void test_bl_late_result_while_another_attempt_is_awaited(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    TEST_ASSERT_TRUE(ble_links_attempt_give_up(&l));

    ble_links_attempt_begin(&l, &peer_b);
    // A's late result must not be taken for B's.
    TEST_ASSERT_EQUAL(BLE_LINKS_STALE_UP, connect_event(&peer_a, true, 2));
    TEST_ASSERT_TRUE(l.pending);
    TEST_ASSERT_EQUAL_UINT(2, ble_links_count(&l));

    TEST_ASSERT_EQUAL(BLE_LINKS_CURRENT_UP, connect_event(&peer_b, true, 4));
    TEST_ASSERT_EQUAL_UINT(2, ble_links_count(&l));

    disconnect_event(&peer_a, 2);
    disconnect_event(&peer_b, 4);
    plugin_task_releases();
    TEST_ASSERT_FALSE(ble_links_any(&l));
}

// The case the old counter could not get right: Bluetooth stops with one link's DISCONNECT
// delivered (queued for release) and another link, the late result of an attempt that was given
// up, never disconnected. Both must end, whenever the plugin task gets to them.
void test_bl_stop_with_a_queued_release_and_a_link_without_disconnect(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    connect_event(&peer_a, true, 1);

    ble_links_attempt_begin(&l, &peer_b);
    TEST_ASSERT_TRUE(ble_links_attempt_give_up(&l));
    TEST_ASSERT_EQUAL(BLE_LINKS_STALE_UP, connect_event(&peer_b, true, 2));

    disconnect_event(&peer_a, 1); // delivered during the stop
    stack_stopped();              // B's never came
    TEST_ASSERT_EQUAL_UINT(2, ble_links_count(&l));
    TEST_ASSERT_EQUAL_UINT(0, l.up_count);

    // Bluetooth is turned on again before the plugin task has run: nothing is cleared, and a new
    // connection is counted on top.
    ble_links_attempt_begin(&l, &peer_c);
    connect_event(&peer_c, true, 1);
    TEST_ASSERT_EQUAL_UINT(3, ble_links_count(&l));

    plugin_task_releases(); // A and B
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));
    TEST_ASSERT_TRUE(was_freed(&peer_a));
    TEST_ASSERT_TRUE(was_freed(&peer_b));

    disconnect_event(&peer_c, 1);
    plugin_task_releases();
    TEST_ASSERT_FALSE(ble_links_any(&l));
}

// A release that finishes after Bluetooth is back on must not take a new connection's count.
void test_bl_late_release_does_not_uncount_a_new_link(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    connect_event(&peer_a, true, 1);
    stack_stopped(); // no DISCONNECT: handed to the plugin task
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));

    ble_links_attempt_begin(&l, &peer_b);
    connect_event(&peer_b, true, 1);
    plugin_task_releases(); // A
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));
    TEST_ASSERT_EQUAL_UINT(1, l.up_count);
}

void test_bl_repeated_or_unknown_disconnect_is_not_counted(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    connect_event(&peer_a, true, 7);
    disconnect_event(&peer_a, 7);
    disconnect_event(&peer_a, 7); // again
    disconnect_event(&peer_b, 9); // a handle that was never up
    TEST_ASSERT_EQUAL_UINT(1, queued_count);
    plugin_task_releases();
    TEST_ASSERT_FALSE(ble_links_any(&l));

    ble_links_released(&l); // a release too many changes nothing
    TEST_ASSERT_FALSE(ble_links_any(&l));
}

void test_bl_link_without_a_peer_just_ends(void) {
    reset();
    TEST_ASSERT_EQUAL(BLE_LINKS_STALE_UP, connect_event(NULL, true, 6));
    TEST_ASSERT_EQUAL_UINT(1, ble_links_count(&l));
    disconnect_event(NULL, 6);
    TEST_ASSERT_EQUAL_UINT(0, queued_count);
    TEST_ASSERT_FALSE(ble_links_any(&l));

    connect_event(NULL, true, 6);
    stack_stopped();
    TEST_ASSERT_EQUAL_UINT(0, queued_count);
    TEST_ASSERT_FALSE(ble_links_any(&l));
}

void test_bl_only_the_latest_abandoned_peer_is_tracked(void) {
    reset();
    ble_links_attempt_begin(&l, &peer_a);
    ble_links_attempt_give_up(&l);
    ble_links_attempt_begin(&l, &peer_b);
    ble_links_attempt_give_up(&l);

    // A is no longer tracked: its late error frees nothing (it stays allocated, as before).
    TEST_ASSERT_EQUAL(BLE_LINKS_STALE_FAILED, connect_event(&peer_a, false, 0));
    TEST_ASSERT_FALSE(was_freed(&peer_a));
    TEST_ASSERT_EQUAL(BLE_LINKS_STALE_FAILED, connect_event(&peer_b, false, 0));
    TEST_ASSERT_TRUE(was_freed(&peer_b));
}

void test_bl_table_holds_the_stack_maximum(void) {
    reset();
    static int peers[BLE_LINKS_MAX];
    for (int i = 0; i < BLE_LINKS_MAX; i++) {
        ble_links_attempt_begin(&l, &peers[i]);
        connect_event(&peers[i], true, (uint16_t)(10 + i));
    }
    TEST_ASSERT_EQUAL_UINT(BLE_LINKS_MAX, ble_links_count(&l));

    for (int i = 0; i < BLE_LINKS_MAX; i++) disconnect_event(&peers[i], (uint16_t)(10 + i));
    plugin_task_releases();
    TEST_ASSERT_FALSE(ble_links_any(&l));
    TEST_ASSERT_EQUAL_UINT(BLE_LINKS_MAX, freed_count);
}
