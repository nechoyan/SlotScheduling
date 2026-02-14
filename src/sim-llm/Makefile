CC ?= cc
CFLAGS ?= -O2 -g -std=c11
CFLAGS += -Wall -Wextra -Werror
CFLAGS += -I. -I../graph-algo
LDFLAGS ?=
LDLIBS ?= -lm

SIM_SRCS = \
	main.c \
	sim_core.c \
	trace.c \
	controller_model.c \
	metrics.c \
	workload_ring.c \
	scheduler_bmatch4.c \
	scheduler_fp1x1_adapter.c \
	scheduler_random.c \
	../graph-algo/sched_bmatch4.c

SIM_OBJS = $(SIM_SRCS:.c=.o)
TARGET = sim_llm

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SIM_OBJS)
	$(CC) $(CFLAGS) $(SIM_OBJS) -o $@ $(LDFLAGS) $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(SIM_OBJS)
