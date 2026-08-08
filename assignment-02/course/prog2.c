#include <string.h>

/* Keep the course ABI declarations local so this unit has no repo headers. */
#define COURSE_MESSAGE_SIZE 20
#define COURSE_WINDOW_SIZE 8
#define COURSE_BUFFER_CAPACITY 50
/* Reserved by the course wire format; it is never a cumulative ACK. */
#define COURSE_ACK_NONE 999
#ifndef COURSE_TIMEOUT
#define COURSE_TIMEOUT 100.0F
#endif

enum course_entity {
    COURSE_ENTITY_A = 0,
    COURSE_ENTITY_B = 1
};

struct msg {
    char data[COURSE_MESSAGE_SIZE];
};

struct pkt {
    int seqnum;
    int acknum;
    int checksum;
    char payload[COURSE_MESSAGE_SIZE];
};

void tolayer3(int entity, struct pkt packet);
void tolayer5(int entity, char data[COURSE_MESSAGE_SIZE]);
void starttimer(int entity, float increment);
void stoptimer(int entity);

#ifdef GBN_TESTING
struct gbn_test_state {
    int base;
    int nextseq;
    int buffer_next;
    int expected_seq;
    int latest_ack;
    int buffered_count;
    int in_flight_count;
    int timer_running;
    int dropped_messages;
};
#endif

struct buffered_message {
    int sequence;
    char data[COURSE_MESSAGE_SIZE];
};

struct endpoint_state {
    int entity;
    /* [base, nextseq) is sent; [nextseq, buffer_next) is queued. */
    int base;
    int nextseq;
    int buffer_next;
    int expected_seq;
    int latest_ack;
    int timer_running;
    int dropped_messages;
    struct buffered_message buffer[COURSE_BUFFER_CAPACITY];
};

static struct endpoint_state endpoint_a;
static struct endpoint_state endpoint_b;

static int packet_checksum(const struct pkt *packet)
{
    /* Corrupt headers may be extreme; unsigned addition stays defined. */
    unsigned int checksum = (unsigned int)packet->seqnum
                            + (unsigned int)packet->acknum;

    for (int index = 0; index < COURSE_MESSAGE_SIZE; ++index) {
        checksum += (unsigned char)packet->payload[index];
    }
    return (int)checksum;
}

static int packet_is_valid(const struct pkt *packet)
{
    return packet->checksum == packet_checksum(packet);
}

static void initialize_endpoint(struct endpoint_state *endpoint, int entity)
{
    memset(endpoint, 0, sizeof(*endpoint));
    endpoint->entity = entity;
    endpoint->base = 1;
    endpoint->nextseq = 1;
    endpoint->buffer_next = 1;
    endpoint->expected_seq = 1;
    endpoint->latest_ack = COURSE_ACK_NONE;
}

static void start_endpoint_timer(struct endpoint_state *endpoint)
{
    starttimer(endpoint->entity, COURSE_TIMEOUT);
    endpoint->timer_running = 1;
}

static void stop_endpoint_timer(struct endpoint_state *endpoint)
{
    if (endpoint->timer_running) {
        stoptimer(endpoint->entity);
        endpoint->timer_running = 0;
    }
}

static void transmit_buffered(struct endpoint_state *endpoint, int sequence)
{
    const struct buffered_message *buffered =
        &endpoint->buffer[sequence % COURSE_BUFFER_CAPACITY];
    struct pkt packet;

    /* Rebuild so every send carries the endpoint's newest cumulative ACK. */
    packet.seqnum = buffered->sequence;
    packet.acknum = endpoint->latest_ack;
    memcpy(packet.payload, buffered->data, sizeof(packet.payload));
    packet.checksum = packet_checksum(&packet);
    tolayer3(endpoint->entity, packet);
}

static void fill_send_window(struct endpoint_state *endpoint)
{
    while (endpoint->nextseq < endpoint->buffer_next
           && endpoint->nextseq < endpoint->base + COURSE_WINDOW_SIZE) {
        transmit_buffered(endpoint, endpoint->nextseq);
        endpoint->nextseq += 1;
    }
}

static void endpoint_output(struct endpoint_state *endpoint,
                            struct msg message)
{
    const int buffered_count = endpoint->buffer_next - endpoint->base;
    const int was_empty = endpoint->base == endpoint->nextseq;
    int sequence;
    struct buffered_message *buffered;

    if (buffered_count >= COURSE_BUFFER_CAPACITY) {
        endpoint->dropped_messages += 1;
        return;
    }

    sequence = endpoint->buffer_next;
    buffered = &endpoint->buffer[sequence % COURSE_BUFFER_CAPACITY];
    buffered->sequence = sequence;
    memcpy(buffered->data, message.data, sizeof(buffered->data));
    endpoint->buffer_next += 1;

    fill_send_window(endpoint);
    if (was_empty) {
        start_endpoint_timer(endpoint);
    }
}

static void accept_cumulative_ack(struct endpoint_state *endpoint,
                                  int acknowledgement)
{
    if (acknowledgement == COURSE_ACK_NONE
        || acknowledgement < endpoint->base
        || acknowledgement >= endpoint->nextseq) {
        return;
    }

    stop_endpoint_timer(endpoint);
    endpoint->base = acknowledgement + 1;
    fill_send_window(endpoint);
    if (endpoint->base < endpoint->nextseq) {
        start_endpoint_timer(endpoint);
    }
}

static void endpoint_input(struct endpoint_state *endpoint, struct pkt packet)
{
    if (!packet_is_valid(&packet)) {
        return;
    }

    if (packet.seqnum == endpoint->expected_seq) {
        endpoint->latest_ack = packet.seqnum;
        endpoint->expected_seq += 1;
        tolayer5(endpoint->entity, packet.payload);
    } else {
        /* A later data packet can piggyback the previous cumulative ACK. */
        endpoint->latest_ack = endpoint->expected_seq - 1;
    }
    /* The course variant deliberately emits no ACK-only packet here. */
    accept_cumulative_ack(endpoint, packet.acknum);
}

static void endpoint_timeout(struct endpoint_state *endpoint)
{
    if (endpoint->base >= endpoint->nextseq) {
        endpoint->timer_running = 0;
        return;
    }

    endpoint->timer_running = 0;
    for (int sequence = endpoint->base;
         sequence < endpoint->nextseq;
         ++sequence) {
        transmit_buffered(endpoint, sequence);
    }
    start_endpoint_timer(endpoint);
}

void A_output(struct msg message)
{
    endpoint_output(&endpoint_a, message);
}

void A_input(struct pkt packet)
{
    endpoint_input(&endpoint_a, packet);
}

void A_timerinterrupt(void)
{
    endpoint_timeout(&endpoint_a);
}

void A_init(void)
{
    initialize_endpoint(&endpoint_a, COURSE_ENTITY_A);
}

void B_output(struct msg message)
{
    endpoint_output(&endpoint_b, message);
}

void B_input(struct pkt packet)
{
    endpoint_input(&endpoint_b, packet);
}

void B_timerinterrupt(void)
{
    endpoint_timeout(&endpoint_b);
}

void B_init(void)
{
    initialize_endpoint(&endpoint_b, COURSE_ENTITY_B);
}

#ifdef GBN_TESTING
static struct endpoint_state *endpoint_for(int entity)
{
    return entity == COURSE_ENTITY_A ? &endpoint_a : &endpoint_b;
}

void gbn_test_get_state(int entity, struct gbn_test_state *state)
{
    const struct endpoint_state *endpoint;

    if (state == 0) {
        return;
    }
    endpoint = endpoint_for(entity);
    state->base = endpoint->base;
    state->nextseq = endpoint->nextseq;
    state->buffer_next = endpoint->buffer_next;
    state->expected_seq = endpoint->expected_seq;
    state->latest_ack = endpoint->latest_ack;
    state->buffered_count = endpoint->buffer_next - endpoint->base;
    state->in_flight_count = endpoint->nextseq - endpoint->base;
    state->timer_running = endpoint->timer_running;
    state->dropped_messages = endpoint->dropped_messages;
}

int gbn_test_checksum(const struct pkt *packet)
{
    return packet == 0 ? 0 : packet_checksum(packet);
}
#endif
