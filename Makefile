CXX ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wpedantic

ifeq ($(OS),Windows_NT)
TARGET := usbpv_capture.exe
LDLIBS := -static
LDLIBS += -lwinusb -lsetupapi -ladvapi32 -lole32
NATIVE_SOURCES := src/usbpv_native.cpp src/usbpv_protocol.cpp
NATIVE_HEADER := build-make/usbpv_fpga.hpp
NATIVE_CPPFLAGS := -Ibuild-make
SAMPLE_LIBS := -lpthread
else
TARGET := usbpv_capture
LDLIBS := -pthread $(shell pkg-config --libs libusb-1.0)
NATIVE_SOURCES := src/usbpv_native_linux.cpp src/usbpv_protocol.cpp
NATIVE_HEADER := build-make/usbpv_fpga.hpp
NATIVE_CPPFLAGS := -Ibuild-make $(patsubst -I%,-isystem %,$(shell pkg-config --cflags libusb-1.0))
SAMPLE_LIBS := -ldl -pthread
endif

.PHONY: all clean sample

all: $(TARGET)

NATIVE_SOURCES += src/usbpv_v3.cpp
$(TARGET): src/usbpv_pre.hpp
$(TARGET): src/usbpv_capture.cpp src/usbpv_output.cpp src/usbpv_output.hpp src/usbpv_queue.hpp src/usbpv_capture_queue.hpp include/usbpv_lib.h $(NATIVE_SOURCES) $(NATIVE_HEADER) src/usbpv_protocol.hpp src/usbpv_native.hpp src/usbpv_device_scan.hpp src/usbpv_native_start.hpp src/usbpv_v3.hpp
	$(CXX) $(CXXFLAGS) $(NATIVE_CPPFLAGS) -Iinclude -o $@ src/usbpv_capture.cpp src/usbpv_output.cpp $(NATIVE_SOURCES) $(LDLIBS)

build-make/usbpv_fpga.hpp: tools/embed-fpga.cmake vendor/v3/capture.bin
	cmake -E make_directory build-make
	cmake -DINPUT=vendor/v3/capture.bin -DOUTPUT=$@ -P tools/embed-fpga.cmake

# Preserve the vendor's original console sample as an explicit target.
sample: usbpv_test_lib

usbpv_test_lib: examples/cpp/vendor_sample.cpp include/usbpv_lib.h
	$(CXX) -O2 -std=gnu++11 -Wall -Wextra -Iinclude -o $@ examples/cpp/vendor_sample.cpp $(SAMPLE_LIBS)

clean:
	rm -f $(TARGET) usbpv_test_lib
