# Project 1 - Thread scheduling with GTthreads

**Release Date: Aug 25**

**Due Date: Sep 15, 11:59 PM**

------

The goal of the project is to understand and implement the **credit scheduler** in a user-level threads library.

The deliverables are: 
1. A report separately submitted
2. `Detailed_output.csv` and `Detailed_output_with_lb.csv` having the stats of each thread run without load balancer and with load balancer respectively
3. `cummulative_output.csv` and `cummulative_output_with_lb.csv` having combined results without and with load balancer respectively
4. `src` directory having the source code
6. `plot.py` to produce the graphs which are also included in the report


## Steps to run makefile
1. Type 'make all' to compile the GTThreads library and the matrix program
2. Type 'make debug' for compiling with `DEBUG` flag, which will pring log lines on the terminal for yield and load balancing
3. Type 'make clean' for deleting all the executables and libraries
4. './bin/matrix -s 1 -lb' to run the matrix program
