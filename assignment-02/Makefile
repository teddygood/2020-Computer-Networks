CC = gcc

PROJECT_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BUILD_DIR ?= $(PROJECT_ROOT)/build
OBJ_DIR := $(BUILD_DIR)/obj

BASE_CFLAGS := -std=c11 -O2 -Wall -Wextra -Wpedantic -Werror

COURSE_SOURCE := $(PROJECT_ROOT)/course/prog2.c
COURSE_TEST_SOURCE := $(PROJECT_ROOT)/tests/test_course_prog2.c
COURSE_SIM_SOURCES := \
	$(PROJECT_ROOT)/tests/support/course_emulator.c \
	$(PROJECT_ROOT)/tests/test_course_simulation.c

COURSE_OBJECT := $(OBJ_DIR)/course/prog2.o
COURSE_TEST_APP := $(BUILD_DIR)/course-gbn-tests
COURSE_SIM_APP := $(BUILD_DIR)/course-simulation-tests
COURSE_TRACE_LOG := $(BUILD_DIR)/course-profile-trace.log

.PHONY: all test course-test course-sim-test course-check clean

all: course-check

test: course-test course-sim-test

course-test: $(COURSE_TEST_APP)
	$(COURSE_TEST_APP) $(TEST)

course-sim-test: $(COURSE_SIM_APP)
	@$(COURSE_SIM_APP) $(TEST) 2>$(COURSE_TRACE_LOG) || { \
		status=$$?; tail -n 40 $(COURSE_TRACE_LOG); exit $$status; \
	}
	@tail -n 1 $(COURSE_TRACE_LOG)
	@echo "course simulator trace: $(COURSE_TRACE_LOG)"

course-check: $(COURSE_OBJECT)

$(COURSE_TEST_APP): $(COURSE_SOURCE) $(COURSE_TEST_SOURCE) \
		$(PROJECT_ROOT)/course/course_api.h
	@mkdir -p $(@D)
	$(CC) -I$(PROJECT_ROOT)/course $(BASE_CFLAGS) $(CFLAGS) \
		-DGBN_TESTING $(COURSE_SOURCE) $(COURSE_TEST_SOURCE) \
		$(LDFLAGS) -o $@

$(COURSE_SIM_APP): $(COURSE_SOURCE) $(COURSE_SIM_SOURCES) \
		$(PROJECT_ROOT)/course/course_api.h \
		$(PROJECT_ROOT)/tests/support/course_emulator.h
	@mkdir -p $(@D)
	$(CC) -I$(PROJECT_ROOT)/course -I$(PROJECT_ROOT)/tests/support \
		$(BASE_CFLAGS) $(CFLAGS) -DGBN_TESTING \
		$(COURSE_SOURCE) $(COURSE_SIM_SOURCES) $(LDFLAGS) -o $@

$(COURSE_OBJECT): $(COURSE_SOURCE)
	@mkdir -p $(@D)
	$(CC) $(BASE_CFLAGS) $(CFLAGS) -c $< -o $@

clean:
	$(RM) -r $(BUILD_DIR)
