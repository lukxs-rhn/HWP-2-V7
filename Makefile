# Makefile – HWP Versuch 7. Eigentümer: Lead.
#   make        -> hwp7      (echtes B15, Laborrechner, braucht -lb15fdrv)
#   make sim    -> hwp7_sim  (Simulation, jeder Linux-Rechner)
#   make test   -> baut hwp7_sim und startet tests/run_all.sh
#   make clean

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O3 -Wall -Wextra
COMMON   := src/main.cpp src/common/config.cpp src/common/log.cpp \
            src/phy/phy.cpp \
            src/link/link.cpp src/link/frame.cpp src/link/crc16.cpp
HEADERS  := $(wildcard src/*/*.hpp)

all: hwp7

hwp7: $(COMMON) src/phy/port_b15.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -o $@ $(COMMON) src/phy/port_b15.cpp -lb15fdrv

sim: hwp7_sim
hwp7_sim: $(COMMON) src/phy/port_sim.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -DHWP_SIM -o $@ $(COMMON) src/phy/port_sim.cpp

test: hwp7_sim
	bash tests/run_all.sh

clean:
	rm -f hwp7 hwp7_sim

.PHONY: all sim test clean
