#include "course_api.h"

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define MAX_CAPTURED_PACKETS 512

struct harness {
    struct pkt packets[MAX_CAPTURED_PACKETS];
    int packet_entities[MAX_CAPTURED_PACKETS];
    int packet_count;
    int timer_start_count[2];
    int timer_stop_count[2];
    float last_timer_increment[2];
    int timer_active[2];
    int duplicate_timer_starts;
    int invalid_timer_stops;
    int delivered_count[2];
    char delivered[2][MAX_CAPTURED_PACKETS][COURSE_MESSAGE_SIZE];
};

static struct harness capture;

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n",                    \
                    __FILE__, __LINE__, #condition);                           \
            return false;                                                      \
        }                                                                      \
    } while (false)

void tolayer3(int entity, struct pkt packet)
{
    if (capture.packet_count < MAX_CAPTURED_PACKETS) {
        capture.packet_entities[capture.packet_count] = entity;
        capture.packets[capture.packet_count] = packet;
    }
    capture.packet_count += 1;
}

void tolayer5(int entity, char data[COURSE_MESSAGE_SIZE])
{
    const int delivery = capture.delivered_count[entity];

    if (delivery < MAX_CAPTURED_PACKETS) {
        memcpy(capture.delivered[entity][delivery], data, COURSE_MESSAGE_SIZE);
    }
    capture.delivered_count[entity] += 1;
}

void starttimer(int entity, float increment)
{
    if (capture.timer_active[entity]) {
        capture.duplicate_timer_starts += 1;
    }
    capture.timer_active[entity] = 1;
    capture.timer_start_count[entity] += 1;
    capture.last_timer_increment[entity] = increment;
}

void stoptimer(int entity)
{
    if (!capture.timer_active[entity]) {
        capture.invalid_timer_stops += 1;
    }
    capture.timer_active[entity] = 0;
    capture.timer_stop_count[entity] += 1;
}

static struct msg repeated_message(char value)
{
    struct msg message;

    memset(message.data, value, sizeof(message.data));
    return message;
}

static struct pkt data_packet(int sequence, int acknowledgement, char value)
{
    struct pkt packet;

    packet.seqnum = sequence;
    packet.acknum = acknowledgement;
    memset(packet.payload, value, sizeof(packet.payload));
    packet.checksum = sequence + acknowledgement
                      + COURSE_MESSAGE_SIZE * (unsigned char)value;
    return packet;
}

static void reset_protocol(void)
{
    memset(&capture, 0, sizeof(capture));
    A_init();
    B_init();
}

static void fire_timer(int entity)
{
    capture.timer_active[entity] = 0;
    if (entity == COURSE_ENTITY_A) {
        A_timerinterrupt();
    } else {
        B_timerinterrupt();
    }
}

static bool a_output_sends_first_course_packet_and_starts_one_timer(void)
{
    const struct msg message = repeated_message('a');
    struct gbn_test_state state;

    reset_protocol();
    CHECK(COURSE_TIMEOUT == 100.0F);
    A_output(message);

    CHECK(capture.packet_count == 1);
    CHECK(capture.packet_entities[0] == COURSE_ENTITY_A);
    CHECK(capture.packets[0].seqnum == 1);
    CHECK(capture.packets[0].acknum == COURSE_ACK_NONE);
    CHECK(memcmp(capture.packets[0].payload,
                 message.data,
                 COURSE_MESSAGE_SIZE) == 0);
    CHECK(capture.packets[0].checksum ==
          1 + COURSE_ACK_NONE + COURSE_MESSAGE_SIZE * 'a');
    CHECK(gbn_test_checksum(&capture.packets[0]) ==
          capture.packets[0].checksum);
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 1);
    CHECK(capture.timer_start_count[COURSE_ENTITY_B] == 0);
    CHECK(capture.last_timer_increment[COURSE_ENTITY_A] == COURSE_TIMEOUT);

    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 1);
    CHECK(state.nextseq == 2);
    CHECK(state.buffer_next == 2);
    CHECK(state.expected_seq == 1);
    CHECK(state.latest_ack == COURSE_ACK_NONE);
    CHECK(state.buffered_count == 1);
    CHECK(state.in_flight_count == 1);
    CHECK(state.timer_running == 1);
    return true;
}

static bool b_output_uses_independent_mirrored_course_state(void)
{
    const struct msg message = repeated_message('b');
    struct gbn_test_state state_a;
    struct gbn_test_state state_b;

    reset_protocol();
    B_output(message);

    CHECK(capture.packet_count == 1);
    CHECK(capture.packet_entities[0] == COURSE_ENTITY_B);
    CHECK(capture.packets[0].seqnum == 1);
    CHECK(capture.packets[0].acknum == COURSE_ACK_NONE);
    CHECK(memcmp(capture.packets[0].payload,
                 message.data,
                 COURSE_MESSAGE_SIZE) == 0);
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 0);
    CHECK(capture.timer_start_count[COURSE_ENTITY_B] == 1);

    gbn_test_get_state(COURSE_ENTITY_A, &state_a);
    gbn_test_get_state(COURSE_ENTITY_B, &state_b);
    CHECK(state_a.base == 1);
    CHECK(state_a.nextseq == 1);
    CHECK(state_a.buffered_count == 0);
    CHECK(state_b.base == 1);
    CHECK(state_b.nextseq == 2);
    CHECK(state_b.buffered_count == 1);
    return true;
}

static bool in_order_data_is_delivered_without_an_ack_only_packet(void)
{
    const struct pkt packet = data_packet(1, COURSE_ACK_NONE, 'x');
    struct gbn_test_state state;

    reset_protocol();
    B_input(packet);

    CHECK(capture.delivered_count[COURSE_ENTITY_B] == 1);
    CHECK(memcmp(capture.delivered[COURSE_ENTITY_B][0],
                 packet.payload,
                 COURSE_MESSAGE_SIZE) == 0);
    CHECK(capture.packet_count == 0);
    CHECK(capture.timer_start_count[COURSE_ENTITY_B] == 0);
    gbn_test_get_state(COURSE_ENTITY_B, &state);
    CHECK(state.expected_seq == 2);
    CHECK(state.latest_ack == 1);
    return true;
}

static bool cumulative_ack_slides_window_and_drains_buffer(void)
{
    struct gbn_test_state state;
    struct pkt incoming;

    reset_protocol();
    for (int index = 0; index < COURSE_WINDOW_SIZE + 2; ++index) {
        A_output(repeated_message((char)('a' + index)));
    }
    CHECK(capture.packet_count == COURSE_WINDOW_SIZE);
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 1);

    incoming = data_packet(1, 4, 'z');
    A_input(incoming);

    CHECK(capture.packet_count == COURSE_WINDOW_SIZE + 2);
    CHECK(capture.packets[COURSE_WINDOW_SIZE].seqnum == 9);
    CHECK(capture.packets[COURSE_WINDOW_SIZE + 1].seqnum == 10);
    CHECK(capture.packets[COURSE_WINDOW_SIZE].acknum == 1);
    CHECK(capture.packets[COURSE_WINDOW_SIZE + 1].acknum == 1);
    CHECK(capture.timer_stop_count[COURSE_ENTITY_A] == 1);
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 2);

    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 5);
    CHECK(state.nextseq == 11);
    CHECK(state.buffer_next == 11);
    CHECK(state.buffered_count == 6);
    CHECK(state.in_flight_count == 6);
    CHECK(state.timer_running == 1);
    CHECK(state.expected_seq == 2);
    CHECK(state.latest_ack == 1);
    return true;
}

static bool timeout_retransmits_whole_window_with_latest_ack(void)
{
    struct gbn_test_state state;

    reset_protocol();
    for (int index = 0; index < 3; ++index) {
        A_output(repeated_message((char)('a' + index)));
    }
    A_input(data_packet(1, COURSE_ACK_NONE, 'r'));
    CHECK(capture.packet_count == 3);

    fire_timer(COURSE_ENTITY_A);

    CHECK(capture.packet_count == 6);
    for (int index = 0; index < 3; ++index) {
        const struct pkt *packet = &capture.packets[3 + index];

        CHECK(packet->seqnum == index + 1);
        CHECK(packet->acknum == 1);
        CHECK(packet->checksum == gbn_test_checksum(packet));
    }
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 2);
    CHECK(capture.timer_stop_count[COURSE_ENTITY_A] == 0);
    CHECK(capture.duplicate_timer_starts == 0);
    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.in_flight_count == 3);
    CHECK(state.timer_running == 1);
    return true;
}


static bool corrupt_out_of_order_and_duplicate_data_are_ignored(void)
{
    struct pkt corrupt = data_packet(1, 1, 'c');
    const struct pkt out_of_order =
        data_packet(2, COURSE_ACK_NONE, 'o');
    const struct pkt in_order = data_packet(1, COURSE_ACK_NONE, 'i');
    struct gbn_test_state state_a;
    struct gbn_test_state state_b;

    reset_protocol();
    A_output(repeated_message('a'));

    corrupt.payload[COURSE_MESSAGE_SIZE - 1] ^= 1;
    A_input(corrupt);
    corrupt = data_packet(1, 1, 'c');
    corrupt.checksum ^= 1;
    A_input(corrupt);
    gbn_test_get_state(COURSE_ENTITY_A, &state_a);
    CHECK(state_a.base == 1);
    CHECK(state_a.expected_seq == 1);
    CHECK(capture.delivered_count[COURSE_ENTITY_A] == 0);

    B_input(out_of_order);
    CHECK(capture.delivered_count[COURSE_ENTITY_B] == 0);
    B_input(in_order);
    B_input(in_order);

    CHECK(capture.delivered_count[COURSE_ENTITY_B] == 1);
    CHECK(memcmp(capture.delivered[COURSE_ENTITY_B][0],
                 in_order.payload,
                 COURSE_MESSAGE_SIZE) == 0);
    CHECK(capture.packet_count == 1);
    gbn_test_get_state(COURSE_ENTITY_B, &state_b);
    CHECK(state_b.expected_seq == 2);
    CHECK(state_b.latest_ack == 1);
    return true;
}

static bool valid_out_of_order_before_seq_one_prepares_ack_zero(void)
{
    struct gbn_test_state state;

    reset_protocol();
    B_input(data_packet(2, COURSE_ACK_NONE, 'o'));
    CHECK(capture.packet_count == 0);
    CHECK(capture.delivered_count[COURSE_ENTITY_B] == 0);

    B_output(repeated_message('b'));

    CHECK(capture.packet_count == 1);
    CHECK(capture.packet_entities[0] == COURSE_ENTITY_B);
    CHECK(capture.packets[0].seqnum == 1);
    CHECK(capture.packets[0].acknum == 0);
    CHECK(capture.packets[0].checksum == gbn_test_checksum(&capture.packets[0]));
    gbn_test_get_state(COURSE_ENTITY_B, &state);
    CHECK(state.expected_seq == 1);
    CHECK(state.latest_ack == 0);
    return true;
}

static bool checksum_covers_header_and_all_twenty_payload_bytes(void)
{
    const struct pkt packet = data_packet(7, 3, 'q');
    struct pkt changed;

    CHECK(gbn_test_checksum(&packet) == packet.checksum);

    changed = packet;
    changed.seqnum += 1;
    CHECK(gbn_test_checksum(&changed) != packet.checksum);

    changed = packet;
    changed.acknum += 1;
    CHECK(gbn_test_checksum(&changed) != packet.checksum);

    changed = packet;
    changed.payload[0] += 1;
    CHECK(gbn_test_checksum(&changed) != packet.checksum);

    changed = packet;
    changed.payload[COURSE_MESSAGE_SIZE - 1] += 1;
    CHECK(gbn_test_checksum(&changed) != packet.checksum);

    changed = packet;
    changed.checksum ^= 1;
    CHECK(changed.checksum != gbn_test_checksum(&changed));
    return true;
}

static bool extreme_corrupt_header_is_ignored_without_state_change(void)
{
    struct pkt corrupt = data_packet(1, 1, 'c');
    struct gbn_test_state state;

    reset_protocol();
    A_output(repeated_message('a'));
    corrupt.seqnum = INT_MAX;
    A_input(corrupt);

    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 1);
    CHECK(state.expected_seq == 1);
    CHECK(state.in_flight_count == 1);
    CHECK(capture.delivered_count[COURSE_ENTITY_A] == 0);
    CHECK(capture.timer_stop_count[COURSE_ENTITY_A] == 0);
    return true;
}

static bool checksum_handles_extreme_header_without_signed_overflow(void)
{
    struct pkt packet = data_packet(1, 1, 'x');

    packet.seqnum = INT_MAX;
    packet.acknum = INT_MAX;
    (void)gbn_test_checksum(&packet);
    return true;
}

static bool sentinel_stale_and_full_cumulative_ack_have_course_semantics(void)
{
    struct gbn_test_state state;

    reset_protocol();
    A_output(repeated_message('a'));
    A_output(repeated_message('b'));

    A_input(data_packet(1, COURSE_ACK_NONE, 'x'));
    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 1);
    CHECK(state.in_flight_count == 2);
    CHECK(state.timer_running == 1);
    CHECK(capture.timer_stop_count[COURSE_ENTITY_A] == 0);

    A_input(data_packet(2, 2, 'y'));
    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 3);
    CHECK(state.in_flight_count == 0);
    CHECK(state.buffered_count == 0);
    CHECK(state.timer_running == 0);
    CHECK(capture.timer_stop_count[COURSE_ENTITY_A] == 1);
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 1);

    A_input(data_packet(3, 1, 'z'));
    A_input(data_packet(4, 20, 'w'));
    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 3);
    CHECK(state.timer_running == 0);
    CHECK(capture.timer_stop_count[COURSE_ENTITY_A] == 1);
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 1);
    CHECK(capture.packet_count == 2);
    CHECK(capture.duplicate_timer_starts == 0);
    CHECK(capture.invalid_timer_stops == 0);
    return true;
}

static bool reserved_ack_999_is_ignored_even_inside_outstanding_window(void)
{
    struct gbn_test_state state;
    int remote_sequence = 1;

    reset_protocol();
    for (int batch = 0; batch < 124; ++batch) {
        for (int offset = 0; offset < COURSE_WINDOW_SIZE; ++offset) {
            A_output(repeated_message('a'));
        }
        A_input(data_packet(remote_sequence,
                            (batch + 1) * COURSE_WINDOW_SIZE,
                            'r'));
        remote_sequence += 1;
    }

    for (int offset = 0; offset < COURSE_WINDOW_SIZE; ++offset) {
        A_output(repeated_message('z'));
    }
    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 993);
    CHECK(state.nextseq == 1001);
    CHECK(state.in_flight_count == COURSE_WINDOW_SIZE);

    A_input(data_packet(remote_sequence, COURSE_ACK_NONE, 's'));

    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 993);
    CHECK(state.nextseq == 1001);
    CHECK(state.in_flight_count == COURSE_WINDOW_SIZE);
    CHECK(state.timer_running == 1);
    CHECK(capture.duplicate_timer_starts == 0);
    CHECK(capture.invalid_timer_stops == 0);
    return true;
}

static bool fifty_slot_ring_rejects_then_reuses_after_full_drain(void)
{
    struct gbn_test_state state;
    int remote_sequence = 1;

    reset_protocol();
    for (int index = 0; index < COURSE_BUFFER_CAPACITY; ++index) {
        A_output(repeated_message((char)('a' + index % 26)));
    }
    A_output(repeated_message('!'));

    CHECK(capture.packet_count == COURSE_WINDOW_SIZE);
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 1);
    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 1);
    CHECK(state.nextseq == 9);
    CHECK(state.buffer_next == 51);
    CHECK(state.buffered_count == COURSE_BUFFER_CAPACITY);
    CHECK(state.in_flight_count == COURSE_WINDOW_SIZE);
    CHECK(state.dropped_messages == 1);

    for (int acknowledgement = 8;
         acknowledgement <= 48;
         acknowledgement += 8) {
        A_input(data_packet(remote_sequence,
                            acknowledgement,
                            (char)('A' + remote_sequence)));
        remote_sequence += 1;
    }
    A_input(data_packet(remote_sequence, 50, 'Z'));

    CHECK(capture.packet_count == COURSE_BUFFER_CAPACITY);
    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 51);
    CHECK(state.nextseq == 51);
    CHECK(state.buffer_next == 51);
    CHECK(state.buffered_count == 0);
    CHECK(state.in_flight_count == 0);
    CHECK(state.timer_running == 0);

    A_output(repeated_message('R'));
    CHECK(capture.packet_count == COURSE_BUFFER_CAPACITY + 1);
    CHECK(capture.packets[COURSE_BUFFER_CAPACITY].seqnum == 51);
    CHECK(capture.packets[COURSE_BUFFER_CAPACITY].acknum == 7);
    CHECK(capture.packets[COURSE_BUFFER_CAPACITY].payload[0] == 'R');
    CHECK(capture.packets[COURSE_BUFFER_CAPACITY].checksum ==
          gbn_test_checksum(&capture.packets[COURSE_BUFFER_CAPACITY]));
    CHECK(capture.duplicate_timer_starts == 0);
    CHECK(capture.invalid_timer_stops == 0);
    gbn_test_get_state(COURSE_ENTITY_A, &state);
    CHECK(state.base == 51);
    CHECK(state.nextseq == 52);
    CHECK(state.buffer_next == 52);
    CHECK(state.buffered_count == 1);
    CHECK(state.dropped_messages == 1);
    return true;
}

static bool interleaved_a_and_b_keep_fully_independent_state(void)
{
    struct gbn_test_state state_a;
    struct gbn_test_state state_b;

    reset_protocol();
    A_output(repeated_message('a'));
    B_output(repeated_message('b'));

    B_input(capture.packets[0]);
    A_input(capture.packets[1]);
    CHECK(capture.delivered_count[COURSE_ENTITY_A] == 1);
    CHECK(capture.delivered_count[COURSE_ENTITY_B] == 1);
    CHECK(capture.packet_count == 2);

    A_output(repeated_message('c'));
    B_output(repeated_message('d'));
    CHECK(capture.packets[2].seqnum == 2);
    CHECK(capture.packets[2].acknum == 1);
    CHECK(capture.packets[3].seqnum == 2);
    CHECK(capture.packets[3].acknum == 1);

    B_input(capture.packets[2]);
    A_input(capture.packets[3]);
    CHECK(capture.delivered_count[COURSE_ENTITY_A] == 2);
    CHECK(capture.delivered_count[COURSE_ENTITY_B] == 2);
    CHECK(capture.packet_count == 4);

    fire_timer(COURSE_ENTITY_A);
    fire_timer(COURSE_ENTITY_B);
    CHECK(capture.packet_count == 6);
    CHECK(capture.packet_entities[4] == COURSE_ENTITY_A);
    CHECK(capture.packets[4].seqnum == 2);
    CHECK(capture.packets[4].acknum == 2);
    CHECK(capture.packet_entities[5] == COURSE_ENTITY_B);
    CHECK(capture.packets[5].seqnum == 2);
    CHECK(capture.packets[5].acknum == 2);
    CHECK(capture.packets[4].checksum == gbn_test_checksum(&capture.packets[4]));
    CHECK(capture.packets[5].checksum == gbn_test_checksum(&capture.packets[5]));

    gbn_test_get_state(COURSE_ENTITY_A, &state_a);
    gbn_test_get_state(COURSE_ENTITY_B, &state_b);
    CHECK(state_a.base == 2);
    CHECK(state_a.nextseq == 3);
    CHECK(state_a.expected_seq == 3);
    CHECK(state_b.base == 2);
    CHECK(state_b.nextseq == 3);
    CHECK(state_b.expected_seq == 3);
    CHECK(state_a.timer_running == 1);
    CHECK(state_b.timer_running == 1);
    CHECK(capture.timer_start_count[COURSE_ENTITY_A] == 3);
    CHECK(capture.timer_start_count[COURSE_ENTITY_B] == 3);
    CHECK(capture.timer_stop_count[COURSE_ENTITY_A] == 1);
    CHECK(capture.timer_stop_count[COURSE_ENTITY_B] == 1);
    CHECK(capture.duplicate_timer_starts == 0);
    CHECK(capture.invalid_timer_stops == 0);
    return true;
}

typedef bool (*test_fn)(void);

struct test_case {
    const char *name;
    test_fn function;
};

static const struct test_case tests[] = {
    {"a_output_sends_first_course_packet_and_starts_one_timer",
     a_output_sends_first_course_packet_and_starts_one_timer},
    {"b_output_uses_independent_mirrored_course_state",
     b_output_uses_independent_mirrored_course_state},
    {"in_order_data_is_delivered_without_an_ack_only_packet",
     in_order_data_is_delivered_without_an_ack_only_packet},
    {"cumulative_ack_slides_window_and_drains_buffer",
     cumulative_ack_slides_window_and_drains_buffer},
    {"timeout_retransmits_whole_window_with_latest_ack",
     timeout_retransmits_whole_window_with_latest_ack},
    {"corrupt_out_of_order_and_duplicate_data_are_ignored",
     corrupt_out_of_order_and_duplicate_data_are_ignored},
    {"valid_out_of_order_before_seq_one_prepares_ack_zero",
     valid_out_of_order_before_seq_one_prepares_ack_zero},
    {"checksum_covers_header_and_all_twenty_payload_bytes",
     checksum_covers_header_and_all_twenty_payload_bytes},
    {"extreme_corrupt_header_is_ignored_without_state_change",
     extreme_corrupt_header_is_ignored_without_state_change},
    {"checksum_handles_extreme_header_without_signed_overflow",
     checksum_handles_extreme_header_without_signed_overflow},
    {"sentinel_stale_and_full_cumulative_ack_have_course_semantics",
     sentinel_stale_and_full_cumulative_ack_have_course_semantics},
    {"reserved_ack_999_is_ignored_even_inside_outstanding_window",
     reserved_ack_999_is_ignored_even_inside_outstanding_window},
    {"fifty_slot_ring_rejects_then_reuses_after_full_drain",
     fifty_slot_ring_rejects_then_reuses_after_full_drain},
    {"interleaved_a_and_b_keep_fully_independent_state",
     interleaved_a_and_b_keep_fully_independent_state},
};

int main(int argc, char **argv)
{
    const char *filter = argc > 1 ? argv[1] : 0;
    int passed = 0;
    int selected = 0;

    for (size_t index = 0; index < sizeof(tests) / sizeof(tests[0]); ++index) {
        if (filter != 0 && strcmp(filter, tests[index].name) != 0) {
            continue;
        }
        selected += 1;
        printf("[ RUN  ] %s\n", tests[index].name);
        if (!tests[index].function()) {
            printf("[ FAIL ] %s\n", tests[index].name);
            continue;
        }
        printf("[ PASS ] %s\n", tests[index].name);
        passed += 1;
    }

    if (selected == 0) {
        fprintf(stderr, "No matching test\n");
        return 2;
    }
    printf("%d/%d tests passed\n", passed, selected);
    return passed == selected ? 0 : 1;
}
