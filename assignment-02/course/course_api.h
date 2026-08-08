#ifndef COURSE_API_H
#define COURSE_API_H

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

void A_output(struct msg message);
void A_input(struct pkt packet);
void A_timerinterrupt(void);
void A_init(void);

void B_output(struct msg message);
void B_input(struct pkt packet);
void B_timerinterrupt(void);
void B_init(void);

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

void gbn_test_get_state(int entity, struct gbn_test_state *state);
int gbn_test_checksum(const struct pkt *packet);
#endif

#endif
