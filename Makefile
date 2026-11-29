CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -pthread -O2
LDFLAGS = -lncurses -lrt

all: logpulse loggen

loggen: src/loggen.cpp
	$(CXX) $(CXXFLAGS) src/loggen.cpp -o loggen

logpulse: src/main.cpp src/parser.cpp src/worker.cpp src/ui.cpp src/parser.hpp src/worker.hpp src/buffer.hpp src/ipc.hpp src/ui.hpp
	$(CXX) $(CXXFLAGS) src/main.cpp src/parser.cpp src/worker.cpp src/ui.cpp -o logpulse $(LDFLAGS)

gen: loggen
	./loggen -o data/access.log -n 1000000

run: logpulse
	./logpulse -m lote -t 4 data/access.log

clean:
	rm -f logpulse loggen data/*.log data/*.log.* *.csv
