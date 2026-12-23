CC  = gcc
CXX = g++

TARGET = drowsiness

CFLAGS = -Wall -Wextra -O2 -std=c11 \
         -D_POSIX_C_SOURCE=200809L \
         -I../include

CXXFLAGS = -Wall -Wextra -O2 -std=c++11 \
           -I../include \
           $(shell pkg-config --cflags opencv4)

LDLIBS = -L/usr/lib -lrknnrt -lpthread \
         $(shell pkg-config --libs opencv4) \
         -l:libSDL2-2.0.so.0

OBJS = main.o \
       v4l2_capture.o \
       frame_queue.o \
       display_mailbox.o \
       fatigue_detect.o \
       sdl_output.o \
       opencv_wrapper.o \
       inference.o \
       yolo_postprocess.o

$(TARGET): $(OBJS)
	$(CXX) -o $@ $^ $(LDLIBS)

main.o: main.c
	$(CC) $(CFLAGS) -c $< -o $@

v4l2_capture.o: v4l2_capture.c
	$(CC) $(CFLAGS) -c $< -o $@

frame_queue.o: frame_queue.c
	$(CC) $(CFLAGS) -c $< -o $@

display_mailbox.o: display_mailbox.c
	$(CC) $(CFLAGS) -c $< -o $@

fatigue_detect.o: fatigue_detect.c
	$(CC) $(CFLAGS) -c $< -o $@

sdl_output.o: sdl_output.c
	$(CC) $(CFLAGS) -c $< -o $@

inference.o: inference.c
	$(CC) $(CFLAGS) -c $< -o $@

yolo_postprocess.o: yolo_postprocess.c
	$(CC) $(CFLAGS) -c $< -o $@

opencv_wrapper.o: opencv_wrapper.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: clean
