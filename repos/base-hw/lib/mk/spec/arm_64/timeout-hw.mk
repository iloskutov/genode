SRC_CC += timer_connection_time.cc

# before the include's 'vpath %', which finds base's version of the name
vpath timer_connection_time.cc $(REP_DIR)/src/lib/base/arm_64

include $(REP_DIR)/lib/mk/timeout-hw.inc
