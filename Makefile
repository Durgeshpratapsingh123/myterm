CC = gcc
CFLAGS = -Wall -Wextra -g
LDFLAGS = -lX11

# Source files
SOURCES = myterm.c history.c redirection.c
OBJECTS = $(SOURCES:.c=.o)
HEADERS = history.h redirection.h

# Target executable
TARGET = myterm

# Default target
all: $(TARGET)

# Build the executable
$(TARGET): $(OBJECTS)
	$(CC) $(CFLAGS) -o $(TARGET) $(OBJECTS) $(LDFLAGS)

# Compile source files
%.o: %.c $(HEADERS)
	$(CC) $(CFLAGS) -c $< -o $@

# Clean build files
clean:
	rm -f $(OBJECTS) $(TARGET)

# Run the terminal
run: $(TARGET)
	./$(TARGET)

# Install (optional)
install: $(TARGET)
	cp $(TARGET) /usr/local/bin/

.PHONY: all clean run install