# Compiler and flags
CC = gcc
CFLAGS = -g

# Source files for the static library
SRC = src/gt_kthread.c src/gt_uthread.c src/gt_pq.c src/gt_signal.c src/gt_spinlock.c

# Object files, derived automatically from the source files
OBJ = $(SRC:.c=.o)

# Output files
OUT_LIB = bin/libuthread.a
OUT_EXE = bin/matrix

# Default target: 'all' will be executed if you just run 'make'
all: $(OUT_EXE)

# Rule for a debug build.
# This first cleans the project, then builds it by passing the -DDEBUG
# flag to the compiler via CFLAGS.
debug:
	@echo "Building in DEBUG mode..."
	@$(MAKE) clean
	@$(MAKE) CFLAGS="$(CFLAGS) -DDEBUG" all

# Pattern rule to compile a .c file into a .o file
# $< is the name of the first prerequisite (the .c file)
# $@ is the name of the target (the .o file)
.c.o:
	$(CC) $(CFLAGS) -c $< -o $@

# Rule to create the static library from all the object files
$(OUT_LIB): $(OBJ)
	@echo "Creating static library..."
	@ar rcs $(OUT_LIB) $(OBJ)

# Rule to build the final executable
$(OUT_EXE): $(OUT_LIB) src/gt_matrix.c
	@echo "Compiling and linking executable..."
	@$(CC) $(CFLAGS) src/gt_matrix.c $(OUT_LIB) -o $(OUT_EXE)

# Rule to clean up all generated files
clean:
	@echo "Cleaning up..."
	@rm -f $(OBJ) $(OUT_LIB) $(OUT_EXE)

# Declares targets that are not actual files.
.PHONY: all clean debug
