# Standalone build for outside_ai - independent of olli's own CMake build, like the other tools (see
# ../PROTOCOL.md's "Repo / build layout"). Only dependency is the header-only nlohmann/json checkout that
# olli's own build already expects as a sibling of this repo.

CXX ?= g++
CXXFLAGS = -std=c++17 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -I../../../json/include -I../olli_link

outside_ai: outside_ai.cpp ../olli_link/olli_link.cpp ../olli_link/olli_link.hpp
	$(CXX) $(CXXFLAGS) -o outside_ai outside_ai.cpp ../olli_link/olli_link.cpp

clean:
	rm -f outside_ai

.PHONY: clean
