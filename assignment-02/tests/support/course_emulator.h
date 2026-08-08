#ifndef COURSE_EMULATOR_H
#define COURSE_EMULATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define COURSE_SIM_ENTITY_COUNT 2U

typedef struct {
    uint32_t seed;
    double loss_probability;
    double corruption_probability;
    double mean_interarrival;
    int trace_level;
    size_t measured_messages[COURSE_SIM_ENTITY_COUNT];
    size_t tail_messages[COURSE_SIM_ENTITY_COUNT];
    size_t max_events;
} course_sim_config_t;

typedef struct {
    course_sim_config_t configuration;
    bool completed;
    bool event_budget_exhausted;
    bool measured_order_exact[COURSE_SIM_ENTITY_COUNT];
    double final_time;
    size_t events_processed;
    size_t application_offered[COURSE_SIM_ENTITY_COUNT];
    size_t network_sends[COURSE_SIM_ENTITY_COUNT];
    size_t packets_lost;
    size_t packets_corrupted;
    size_t timer_starts[COURSE_SIM_ENTITY_COUNT];
    size_t timer_stops[COURSE_SIM_ENTITY_COUNT];
    size_t timer_interrupts[COURSE_SIM_ENTITY_COUNT];
    size_t retransmissions[COURSE_SIM_ENTITY_COUNT];
    size_t measured_delivered[COURSE_SIM_ENTITY_COUNT];
    size_t total_delivered[COURSE_SIM_ENTITY_COUNT];
    size_t unexpected_deliveries[COURSE_SIM_ENTITY_COUNT];
    size_t acknowledgements_advanced[COURSE_SIM_ENTITY_COUNT];
    size_t dropped_messages[COURSE_SIM_ENTITY_COUNT];
    size_t final_in_flight[COURSE_SIM_ENTITY_COUNT];
    bool timer_running[COURSE_SIM_ENTITY_COUNT];
    size_t trace_lines_emitted;
    size_t duplicate_timer_starts;
    size_t invalid_timer_stops;
    size_t channel_order_violations;
} course_sim_result_t;

course_sim_config_t course_sim_default_config(void);
bool course_sim_run(const course_sim_config_t *config,
                    course_sim_result_t *result);

#endif
