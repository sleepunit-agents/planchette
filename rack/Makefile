# Planchette for VCV Rack. Build with the Rack 2 SDK:
#   make RACK_DIR=<path to Rack-SDK>            (default: ../../sdk/Rack-SDK, beside this repo)
#   make install                                 (into your Rack user folder's plugins)
RACK_DIR ?= ../../sdk/Rack-SDK

FLAGS += -I../engine/include -Ibridge
# The engine is C++17; the SDK's compile.mk asks for C++11 first, and the later flag wins.
EXTRA_CXXFLAGS += -std=c++17

SOURCES += $(wildcard src/*.cpp) $(wildcard src/engine/*.cpp) bridge/chain.cpp bridge/runner.cpp

DISTRIBUTABLES += res

include $(RACK_DIR)/plugin.mk
