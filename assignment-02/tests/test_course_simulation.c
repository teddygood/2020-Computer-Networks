#include "course_emulator.h"
#include "course_api.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef bool (*test_fn)(void);

typedef struct {
    const char *name;
    test_fn function;
} test_case_t;

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n",                    \
                    __FILE__, __LINE__, #condition);                           \
            return false;                                                      \
        }                                                                      \
    } while (false)

static bool no_fault_bidirectional_run_reuses_ring_without_loss(void)
{
    course_sim_config_t config = course_sim_default_config();
    course_sim_result_t result;

    config.seed = 0x20200808U;
    config.loss_probability = 0.0;
    config.corruption_probability = 0.0;
    config.mean_interarrival = 10.0;
    config.measured_messages[0] = 40U;
    config.measured_messages[1] = 40U;
    config.tail_messages[0] = 24U;
    config.tail_messages[1] = 24U;
    config.max_events = 20000U;

    const bool run_succeeded = course_sim_run(&config, &result);

    {
        fprintf(stderr,
                "no-fault profile: events=%zu offered=%zu/%zu "
                "sends=%zu/%zu delivered=%zu/%zu measured=%zu/%zu "
                "acked=%zu/%zu lost=%zu corrupt=%zu timeouts=%zu/%zu "
                "retransmissions=%zu/%zu dropped=%zu/%zu budget=%d\n",
                result.events_processed,
                result.application_offered[0],
                result.application_offered[1],
                result.network_sends[0],
                result.network_sends[1],
                result.total_delivered[0],
                result.total_delivered[1],
                result.measured_delivered[0],
                result.measured_delivered[1],
                result.acknowledgements_advanced[0],
                result.acknowledgements_advanced[1],
                result.packets_lost,
                result.packets_corrupted,
                result.timer_interrupts[0],
                result.timer_interrupts[1],
                result.retransmissions[0],
                result.retransmissions[1],
                result.dropped_messages[0],
                result.dropped_messages[1],
                result.event_budget_exhausted ? 1 : 0);
    }
    CHECK(run_succeeded);
    CHECK(result.completed);
    CHECK(!result.event_budget_exhausted);
    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        CHECK(result.application_offered[entity] == 64U);
        CHECK(result.measured_delivered[entity] == 40U);
        CHECK(result.measured_order_exact[entity]);
        CHECK(result.unexpected_deliveries[entity] == 0U);
        CHECK(result.acknowledgements_advanced[entity] >= 40U);
        CHECK(result.dropped_messages[entity] == 0U);
    }
    CHECK(result.channel_order_violations == 0U);
    return true;
}

static bool course_profile_recovers_from_loss_and_corruption(void)
{
    course_sim_config_t config = course_sim_default_config();
    course_sim_result_t result;

    config.seed = 0x20200424U;
    config.loss_probability = 0.2;
    config.corruption_probability = 0.2;
    config.mean_interarrival = 10.0;
    config.trace_level = 2;
    config.measured_messages[0] = 20U;
    config.measured_messages[1] = 20U;
    config.tail_messages[0] = 20U;
    config.tail_messages[1] = 20U;
    config.max_events = 200000U;

    const bool run_succeeded = course_sim_run(&config, &result);

    fprintf(stderr,
            "course profile: loss=%.1f corrupt=%.1f mean=%.1f trace=%d "
            "events=%zu trace-lines=%zu offered=%zu/%zu sends=%zu/%zu "
            "measured=%zu/%zu acked=%zu/%zu lost=%zu corrupt=%zu "
            "timeouts=%zu/%zu retransmissions=%zu/%zu dropped=%zu/%zu "
            "budget=%d\n",
            result.configuration.loss_probability,
            result.configuration.corruption_probability,
            result.configuration.mean_interarrival,
            result.configuration.trace_level,
            result.events_processed,
            result.trace_lines_emitted,
            result.application_offered[0],
            result.application_offered[1],
            result.network_sends[0],
            result.network_sends[1],
            result.measured_delivered[0],
            result.measured_delivered[1],
            result.acknowledgements_advanced[0],
            result.acknowledgements_advanced[1],
            result.packets_lost,
            result.packets_corrupted,
            result.timer_interrupts[0],
            result.timer_interrupts[1],
            result.retransmissions[0],
            result.retransmissions[1],
            result.dropped_messages[0],
            result.dropped_messages[1],
            result.event_budget_exhausted ? 1 : 0);

    CHECK(run_succeeded);
    CHECK(result.completed);
    CHECK(!result.event_budget_exhausted);
    CHECK(result.configuration.loss_probability == 0.2);
    CHECK(result.configuration.corruption_probability == 0.2);
    CHECK(result.configuration.mean_interarrival == 10.0);
    CHECK(result.configuration.trace_level == 2);
    CHECK(result.trace_lines_emitted > 0U);
    for (size_t entity = 0U; entity < COURSE_SIM_ENTITY_COUNT; ++entity) {
        CHECK(result.application_offered[entity] == 40U);
        CHECK(result.measured_delivered[entity] == 20U);
        CHECK(result.measured_order_exact[entity]);
        CHECK(result.unexpected_deliveries[entity] == 0U);
        CHECK(result.acknowledgements_advanced[entity] >= 20U);
        CHECK(result.dropped_messages[entity] == 0U);
    }
    CHECK(result.packets_lost > 0U);
    CHECK(result.packets_corrupted > 0U);
    CHECK(result.timer_interrupts[0] + result.timer_interrupts[1] > 0U);
    CHECK(result.retransmissions[0] + result.retransmissions[1] > 0U);
    CHECK(result.duplicate_timer_starts == 0U);
    CHECK(result.invalid_timer_stops == 0U);
    CHECK(result.channel_order_violations == 0U);
    return true;
}

static bool one_sided_finite_stream_has_bounded_ack_stall(void)
{
    course_sim_config_t config = course_sim_default_config();
    course_sim_result_t result;

    config.seed = 0x1a2b3c4dU;
    config.loss_probability = 0.0;
    config.corruption_probability = 0.0;
    config.mean_interarrival = 10.0;
    config.measured_messages[COURSE_ENTITY_A] = 1U;
    config.max_events = 128U;

    CHECK(course_sim_run(&config, &result));
    CHECK(!result.completed);
    CHECK(result.event_budget_exhausted);
    CHECK(result.application_offered[COURSE_ENTITY_A] == 1U);
    CHECK(result.application_offered[COURSE_ENTITY_B] == 0U);
    CHECK(result.measured_delivered[COURSE_ENTITY_A] == 1U);
    CHECK(result.measured_delivered[COURSE_ENTITY_B] == 0U);
    CHECK(result.total_delivered[COURSE_ENTITY_A] == 1U);
    CHECK(result.measured_order_exact[COURSE_ENTITY_A]);
    CHECK(result.unexpected_deliveries[COURSE_ENTITY_A] == 0U);
    CHECK(result.acknowledgements_advanced[COURSE_ENTITY_A] == 0U);
    CHECK(result.final_in_flight[COURSE_ENTITY_A] == 1U);
    CHECK(result.timer_running[COURSE_ENTITY_A]);
    CHECK(result.timer_interrupts[COURSE_ENTITY_A] > 0U);
    CHECK(result.retransmissions[COURSE_ENTITY_A] > 0U);
    CHECK(result.network_sends[COURSE_ENTITY_B] == 0U);
    CHECK(result.dropped_messages[COURSE_ENTITY_A] == 0U);
    CHECK(result.channel_order_violations == 0U);
    return true;
}

static const test_case_t tests[] = {
    {
        "no_fault_bidirectional_run_reuses_ring_without_loss",
        no_fault_bidirectional_run_reuses_ring_without_loss,
    },
    {
        "course_profile_recovers_from_loss_and_corruption",
        course_profile_recovers_from_loss_and_corruption,
    },
    {
        "one_sided_finite_stream_has_bounded_ack_stall",
        one_sided_finite_stream_has_bounded_ack_stall,
    },
};

int main(int argc, char **argv)
{
    const char *filter = argc > 1 ? argv[1] : NULL;
    size_t selected = 0U;
    size_t passed = 0U;

    for (size_t index = 0U; index < sizeof(tests) / sizeof(tests[0]); ++index) {
        if (filter != NULL && strcmp(filter, tests[index].name) != 0) {
            continue;
        }
        selected += 1U;
        if (tests[index].function()) {
            passed += 1U;
            printf("PASS %s\n", tests[index].name);
        } else {
            printf("FAIL %s\n", tests[index].name);
        }
    }

    if (selected == 0U) {
        fprintf(stderr, "no test matched%s%s\n",
                filter == NULL ? "" : ": ", filter == NULL ? "" : filter);
        return 2;
    }
    printf("%zu/%zu tests passed\n", passed, selected);
    return passed == selected ? 0 : 1;
}
