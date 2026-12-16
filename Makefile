RACK_DIR ?= ../Rack-SDK
SOURCES += $(wildcard src/*.cpp)
DISTRIBUTABLES += $(wildcard res/*)
include $(RACK_DIR)/plugin.mk
