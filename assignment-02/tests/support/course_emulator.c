#include "course_emulator.h"

#include "course_api.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    SIM_EVENT_APPLICATION,
    SIM_EVENT_NETWORK,
    SIM_EVENT_TIMER
} sim_event_kind_t;

typedef struct {
    double time;
    uint64_t insertion_order;
    sim_event_kind_t kind;
    int entity;
    size_t application_index;
    uint64_t timer_generation;
    struct pkt packet;
} sim_event_t;

typedef struct {
    course_sim_config_t config;
    course_sim_result_t *result;
    sim_event_t *events;
    size_t event_count;
    size_t event_capacity;
    size_t event_limit;
    double now;
    double last_scheduled_arrival[COURSE_SIM_ENTITY_COUNT];
    double last_processed_arrival[COURSE_SIM_ENTITY_COUNT];
    uint64_t next_insertion_order;
    uint64_t timer_generation[COURSE_SIM_ENTITY_COUNT];
    bool timer_active[COURSE_SIM_ENTITY_COUNT];
    uint32_t random_state;
    size_t next_delivery[COURSE_SIM_ENTITY_COUNT];
    int *seen_sequences[COURSE_SIM_ENTITY_COUNT];
    size_t seen_sequence_count[COURSE_SIM_ENTITY_COUNT];
    size_t seen_sequence_capacity[COURSE_SIM_ENTITY_COUNT];
    struct gbn_test_state initial_state[COURSE_SIM_ENTITY_COUNT];
    bool failed;
} simulation_t;

static simulation_t *active_simulation;

static bool valid_entity(int entity)
{
    return entity == COURSE_ENTITY_A || entity == COURSE_ENTITY_B;
}

static char entity_name(int entity)
{
    return entity == COURSE_ENTITY_A ? 'A' : 'B';
}

static const char *event_name(sim_event_kind_t kind)
{
    if (kind == SIM_EVENT_APPLICATION) {
        return "layer5";
    }
    if (kind == SIM_EVENT_NETWORK) {
        return "layer3";
    }
    return "timer";
}

static void trace_event(simulation_t *simulation, const sim_event_t *event)
{
    if (simulation->config.trace_level < 2) {
        return;
    }
    fprintf(stderr,
            "TRACE time=%.6f event=%s entity=%c\n",
            event->time,
            event_name(event->kind),
            entity_name(event->entity));
    simulation->result->trace_lines_emitted += 1U;
}

static void trace_fault(simulation_t *simulation,
                        const char *fault,
                        int source,
                        int sequence)
{
    if (simulation->config.trace_level < 2) {
        return;
    }
    fprintf(stderr,
            "TRACE time=%.6f fault=%s source=%c seq=%d\n",
            simulation->now,
            fault,
            entity_name(source),
            sequence);
    simulation->result->trace_lines_emitted += 1U;
}

static void trace_timer(simulation_t *simulation,
                        const char *action,
                        int entity)
{
    if (simulation->config.trace_level < 2) {
        return;
    }
    fprintf(stderr,
            "TRACE time=%.6f timer=%s entity=%c\n",
            simulation->now,
            action,
            entity_name(entity));
    simulation->result->trace_lines_emitted += 1U;
}

static size_t total_application_messages(const course_sim_config_t *config,
                                         size_t entity)
{
    return config->measured_messages[entity]
           + config->tail_messages[entity];
}

static uint32_t next_random(simulation_t *simulation)
{
    uint32_t value = simulation->random_state;

    value ^= value << 13U;
    value ^= value >> 17U;
    value ^= value << 5U;
    simulation->random_state = value;
    return value;
}

static double random_unit(simulation_t *simulation)
{
    return (double)next_random(simulation) / 4294967296.0;
}

static bool event_precedes(const sim_event_t *left,
                           const sim_event_t *right)
{
    return left->time < right->time
           || (left->time == right->time
               && left->insertion_order < right->insertion_order);
}

static void swap_events(sim_event_t *left, sim_event_t *right)
{
    const sim_event_t temporary = *left;

    *left = *right;
    *right = temporary;
}

static bool push_event(simulation_t *simulation, sim_event_t event)
{
    size_t index;

    if (simulation->event_count == simulation->event_capacity) {
        size_t next_capacity;
        sim_event_t *grown_events;

        if (simulation->event_capacity == simulation->event_limit) {
            simulation->failed = true;
            return false;
        }
        next_capacity = simulation->event_capacity * 2U;
        if (next_capacity > simulation->event_limit) {
            next_capacity = simulation->event_limit;
        }
        grown_events = realloc(simulation->events,
                               next_capacity * sizeof(*grown_events));
        if (grown_events == NULL) {
            simulation->failed = true;
            return false;
        }
        simulation->events = grown_events;
        simulation->event_capacity = next_capacity;
    }

    event.insertion_order = simulation->next_insertion_order;
    simulation->next_insertion_order += 1U;
    index = simulation->event_count;
    simulation->events[index] = event;
    simulation->event_count += 1U;

    while (index > 0U) {
        const size_t parent = (index - 1U) / 2U;

        if (!event_precedes(&simulation->events[index],
                            &simulation->events[parent])) {
            break;
        }
        swap_events(&simulation->events[index],
                    &simulation->events[parent]);
        index = parent;
    }
    return true;
}

static sim_event_t pop_event(simulation_t *simulation)
{
    const sim_event_t first = simulation->events[0];

    simulation->event_count -= 1U;
    if (simulation->event_count > 0U) {
        size_t index = 0U;

        simulation->events[0] = simulation->events[simulation->event_count];
        for (;;) {
            const size_t left = index * 2U + 1U;
            const size_t right = left + 1U;
            size_t smallest = index;

            if (left < simulation->event_count
                && event_precedes(&simulation->events[left],
                                  &simulation->events[smallest])) {
                smallest = left;
            }
            if (right < simulation->event_count
                && event_precedes(&simulation->events[right],
                                  &simulation->events[smallest])) {
                smallest = right;
            }
            if (smallest == index) {
                break;
            }
            swap_events(&simulation->events[index],
                        &simulation->events[smallest]);
            index = smallest;
        }
    }
    return first;
}

static bool schedule_next_application(simulation_t *simulation,
                                      int entity,
                                      size_t application_index)
{
    sim_event_t event = {0};

    event.time = simulation->now
                 + 2.0 * simulation->config.mean_interarrival
                       * random_unit(simulation);
    event.kind = SIM_EVENT_APPLICATION;
    event.entity = entity;
    event.application_index = application_index;
    return push_event(simulation, event);
}

static void build_message(int source,
                          bool tail,
                          size_t index,
                          char data[COURSE_MESSAGE_SIZE])
{
    memset(data, source == COURSE_ENTITY_A ? 'a' : 'b', COURSE_MESSAGE_SIZE);
    data[0] = source == COURSE_ENTITY_A ? 'A' : 'B';
    data[1] = tail ? 'T' : 'M';
    data[2] = (char)((index >> 24U) & 0xffU);
    data[3] = (char)((index >> 16U) & 0xffU);
    data[4] = (char)((index >> 8U) & 0xffU);
    data[5] = (char)(index & 0xffU);
}

static void process_application_event(simulation_t *simulation,
                                      const sim_event_t *event)
{
    const size_t entity = (size_t)event->entity;
    const size_t measured = simulation->config.measured_messages[entity];
    const size_t total = total_application_messages(&simulation->config,
                                                    entity);
    const bool tail = event->application_index >= measured;
    const size_t message_index = tail
                                     ? event->application_index - measured
                                     : event->application_index;
    struct msg message;

    if (event->application_index + 1U < total) {
        if (!schedule_next_application(simulation,
                                       event->entity,
                                       event->application_index + 1U)) {
            return;
        }
    }

    build_message(event->entity, tail, message_index, message.data);
    simulation->result->application_offered[entity] += 1U;
    if (event->entity == COURSE_ENTITY_A) {
        A_output(message);
    } else {
        B_output(message);
    }
}

static void process_network_event(simulation_t *simulation,
                                  const sim_event_t *event)
{
    const size_t destination = (size_t)event->entity;

    if (event->time < simulation->last_processed_arrival[destination]) {
        simulation->result->channel_order_violations += 1U;
    }
    simulation->last_processed_arrival[destination] = event->time;

    if (event->entity == COURSE_ENTITY_A) {
        A_input(event->packet);
    } else {
        B_input(event->packet);
    }
}

static void process_timer_event(simulation_t *simulation,
                                const sim_event_t *event)
{
    const size_t entity = (size_t)event->entity;

    if (!simulation->timer_active[entity]
        || event->timer_generation
               != simulation->timer_generation[entity]) {
        return;
    }

    simulation->timer_active[entity] = false;
    simulation->result->timer_interrupts[entity] += 1U;
    if (event->entity == COURSE_ENTITY_A) {
        A_timerinterrupt();
    } else {
        B_timerinterrupt();
    }
}

static void refresh_protocol_state(simulation_t *simulation)
{
    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        struct gbn_test_state state;
        const int initial_base = simulation->initial_state[entity].base;

        gbn_test_get_state((int)entity, &state);
        if (state.base >= initial_base) {
            simulation->result->acknowledgements_advanced[entity] =
                (size_t)(state.base - initial_base);
        }
        if (state.dropped_messages >= 0) {
            simulation->result->dropped_messages[entity] =
                (size_t)state.dropped_messages;
        }
        if (state.in_flight_count >= 0) {
            simulation->result->final_in_flight[entity] =
                (size_t)state.in_flight_count;
        }
        simulation->result->timer_running[entity] =
            state.timer_running != 0;
    }
}

static bool target_reached(const simulation_t *simulation)
{
    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        const size_t total = total_application_messages(&simulation->config,
                                                        entity);

        if (simulation->result->application_offered[entity] != total
            || simulation->result->measured_delivered[entity]
                   != simulation->config.measured_messages[entity]
            || simulation->result->acknowledgements_advanced[entity]
                   < simulation->config.measured_messages[entity]) {
            return false;
        }
    }
    return true;
}

static bool sequence_was_seen(simulation_t *simulation,
                              size_t entity,
                              int sequence)
{
    for (size_t index = 0U;
         index < simulation->seen_sequence_count[entity];
         ++index) {
        if (simulation->seen_sequences[entity][index] == sequence) {
            return true;
        }
    }

    if (simulation->seen_sequence_count[entity]
        == simulation->seen_sequence_capacity[entity]) {
        simulation->failed = true;
        return false;
    }
    simulation->seen_sequences[entity]
                              [simulation->seen_sequence_count[entity]] =
        sequence;
    simulation->seen_sequence_count[entity] += 1U;
    return false;
}

void tolayer3(int entity, struct pkt packet)
{
    simulation_t *simulation = active_simulation;
    const int destination = entity == COURSE_ENTITY_A
                                ? COURSE_ENTITY_B
                                : COURSE_ENTITY_A;
    const size_t source_index = (size_t)entity;
    const size_t destination_index = (size_t)destination;
    sim_event_t event = {0};
    double last_arrival;

    if (simulation == NULL || !valid_entity(entity)) {
        if (simulation != NULL) {
            simulation->failed = true;
        }
        return;
    }

    simulation->result->network_sends[source_index] += 1U;
    if (sequence_was_seen(simulation, source_index, packet.seqnum)) {
        simulation->result->retransmissions[source_index] += 1U;
    }

    if (random_unit(simulation) < simulation->config.loss_probability) {
        simulation->result->packets_lost += 1U;
        trace_fault(simulation, "loss", entity, packet.seqnum);
        return;
    }

    last_arrival = simulation->last_scheduled_arrival[destination_index];
    if (last_arrival < simulation->now) {
        last_arrival = simulation->now;
    }
    event.time = last_arrival + 1.0 + 9.0 * random_unit(simulation);
    event.kind = SIM_EVENT_NETWORK;
    event.entity = destination;
    event.packet = packet;
    simulation->last_scheduled_arrival[destination_index] = event.time;

    if (random_unit(simulation)
        < simulation->config.corruption_probability) {
        const double corruption_target = random_unit(simulation);

        simulation->result->packets_corrupted += 1U;
        if (corruption_target < 0.75) {
            event.packet.payload[0] = 'Z';
        } else if (corruption_target < 0.875) {
            event.packet.seqnum = 999999;
        } else {
            event.packet.acknum = 999999;
        }
        trace_fault(simulation, "corruption", entity, packet.seqnum);
    }

    (void)push_event(simulation, event);
}

void tolayer5(int entity, char data[COURSE_MESSAGE_SIZE])
{
    simulation_t *simulation = active_simulation;
    const int source = entity == COURSE_ENTITY_A
                           ? COURSE_ENTITY_B
                           : COURSE_ENTITY_A;
    const size_t source_index = (size_t)source;
    const size_t ordinal = simulation == NULL
                               ? 0U
                               : simulation->next_delivery[source_index];
    char expected[COURSE_MESSAGE_SIZE];
    bool tail;
    size_t message_index;

    if (simulation == NULL || !valid_entity(entity)) {
        if (simulation != NULL) {
            simulation->failed = true;
        }
        return;
    }

    simulation->result->total_delivered[source_index] += 1U;
    tail = ordinal
           >= simulation->config.measured_messages[source_index];
    message_index = tail
                        ? ordinal
                              - simulation->config
                                    .measured_messages[source_index]
                        : ordinal;
    build_message(source, tail, message_index, expected);

    if (ordinal
            >= total_application_messages(&simulation->config, source_index)
        || memcmp(data, expected, COURSE_MESSAGE_SIZE) != 0) {
        simulation->result->measured_order_exact[source_index] = false;
        simulation->result->unexpected_deliveries[source_index] += 1U;
        return;
    }

    if (!tail) {
        simulation->result->measured_delivered[source_index] += 1U;
    }
    simulation->next_delivery[source_index] += 1U;
}

void starttimer(int entity, float increment)
{
    simulation_t *simulation = active_simulation;
    const size_t entity_index = (size_t)entity;
    sim_event_t event = {0};

    if (simulation == NULL || !valid_entity(entity) || increment <= 0.0F) {
        if (simulation != NULL) {
            simulation->failed = true;
        }
        return;
    }

    if (simulation->timer_active[entity_index]) {
        simulation->result->duplicate_timer_starts += 1U;
        return;
    }

    simulation->timer_active[entity_index] = true;
    simulation->timer_generation[entity_index] += 1U;
    simulation->result->timer_starts[entity_index] += 1U;
    trace_timer(simulation, "start", entity);
    event.time = simulation->now + (double)increment;
    event.kind = SIM_EVENT_TIMER;
    event.entity = entity;
    event.timer_generation = simulation->timer_generation[entity_index];
    if (!push_event(simulation, event)) {
        simulation->timer_active[entity_index] = false;
    }
}

void stoptimer(int entity)
{
    simulation_t *simulation = active_simulation;
    const size_t entity_index = (size_t)entity;

    if (simulation == NULL || !valid_entity(entity)) {
        if (simulation != NULL) {
            simulation->failed = true;
        }
        return;
    }

    if (!simulation->timer_active[entity_index]) {
        simulation->result->invalid_timer_stops += 1U;
        return;
    }

    simulation->timer_active[entity_index] = false;
    simulation->timer_generation[entity_index] += 1U;
    simulation->result->timer_stops[entity_index] += 1U;
    trace_timer(simulation, "stop", entity);
}

course_sim_config_t course_sim_default_config(void)
{
    const course_sim_config_t config = {
        .seed = 0x6d2b79f5U,
        .loss_probability = 0.0,
        .corruption_probability = 0.0,
        .mean_interarrival = 10.0,
        .trace_level = 0,
        .measured_messages = {0U, 0U},
        .tail_messages = {0U, 0U},
        .max_events = 10000U,
    };

    return config;
}

static bool config_is_valid(const course_sim_config_t *config)
{
    size_t total_messages = 0U;

    if (config == NULL || config->loss_probability < 0.0
        || config->loss_probability > 1.0
        || config->corruption_probability < 0.0
        || config->corruption_probability > 1.0
        || config->mean_interarrival < 0.0 || config->max_events == 0U) {
        return false;
    }

    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        const size_t entity_total = total_application_messages(config,
                                                               entity);

        if (entity_total > (size_t)INT_MAX - 1U
            || entity_total > SIZE_MAX / sizeof(int)
            || total_messages > SIZE_MAX - entity_total) {
            return false;
        }
        total_messages += entity_total;
    }
    if (config->max_events
        > (SIZE_MAX - total_messages - 4U) / COURSE_WINDOW_SIZE) {
        return false;
    }
    return config->max_events * COURSE_WINDOW_SIZE + total_messages + 4U
           <= SIZE_MAX / sizeof(sim_event_t);
}

static bool allocate_simulation_storage(simulation_t *simulation)
{
    size_t total_messages = 0U;

    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        const size_t capacity =
            total_application_messages(&simulation->config, entity);

        simulation->seen_sequence_capacity[entity] = capacity;
        if (capacity > 0U) {
            simulation->seen_sequences[entity] =
                malloc(capacity * sizeof(*simulation->seen_sequences[entity]));
            if (simulation->seen_sequences[entity] == NULL) {
                return false;
            }
        }
        total_messages += capacity;
    }

    simulation->event_limit = simulation->config.max_events
                                  * COURSE_WINDOW_SIZE
                              + total_messages + 4U;
    simulation->event_capacity = simulation->event_limit < 256U
                                     ? simulation->event_limit
                                     : 256U;
    simulation->events =
        malloc(simulation->event_capacity * sizeof(*simulation->events));
    return simulation->events != NULL;
}

static void free_simulation_storage(simulation_t *simulation)
{
    free(simulation->events);
    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        free(simulation->seen_sequences[entity]);
    }
}

bool course_sim_run(const course_sim_config_t *config,
                    course_sim_result_t *result)
{
    simulation_t simulation;

    if (!config_is_valid(config) || result == NULL
        || active_simulation != NULL) {
        return false;
    }

    memset(&simulation, 0, sizeof(simulation));
    memset(result, 0, sizeof(*result));
    result->configuration = *config;
    simulation.config = *config;
    simulation.result = result;
    simulation.random_state = config->seed == 0U
                                  ? 0x6d2b79f5U
                                  : config->seed;
    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        result->measured_order_exact[entity] = true;
    }

    if (!allocate_simulation_storage(&simulation)) {
        free_simulation_storage(&simulation);
        return false;
    }

    active_simulation = &simulation;
    A_init();
    B_init();
    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        gbn_test_get_state((int)entity, &simulation.initial_state[entity]);
        if (total_application_messages(config, entity) > 0U
            && !schedule_next_application(&simulation, (int)entity, 0U)) {
            simulation.failed = true;
            break;
        }
    }

    refresh_protocol_state(&simulation);
    if (target_reached(&simulation)) {
        result->completed = true;
    }

    while (!simulation.failed && !result->completed
           && simulation.event_count > 0U
           && result->events_processed < config->max_events) {
        const sim_event_t event = pop_event(&simulation);

        simulation.now = event.time;
        result->events_processed += 1U;
        trace_event(&simulation, &event);
        if (event.kind == SIM_EVENT_APPLICATION) {
            process_application_event(&simulation, &event);
        } else if (event.kind == SIM_EVENT_NETWORK) {
            process_network_event(&simulation, &event);
        } else {
            process_timer_event(&simulation, &event);
        }
        refresh_protocol_state(&simulation);
        result->completed = target_reached(&simulation);
    }

    result->final_time = simulation.now;
    result->event_budget_exhausted =
        !result->completed
        && result->events_processed == config->max_events;
    active_simulation = NULL;
    free_simulation_storage(&simulation);
    return !simulation.failed;
}
