#define _GNU_SOURCE
#include <time.h>
#include <stdio.h>
#include <unistd.h>
#include <linux/unistd.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sched.h>
#include <signal.h>
#include <setjmp.h>
#include <errno.h>
#include <assert.h>
#include <string.h>

#include "gt_include.h"

#define ROWS 256
#define COLS ROWS
#define SIZE COLS

#define NUM_CPUS 2
#define NUM_GROUPS NUM_CPUS
#define PER_GROUP_COLS (SIZE / NUM_GROUPS)

#define NUM_THREADS 128
#define PER_THREAD_ROWS (SIZE / NUM_THREADS)

int load_balance = 0;
int sched_policy = 0;

int mat_sizes[4] = {32, 64, 128, 256};
int cred[4] = {25, 50, 75, 100};
long long waitTime[NUM_THREADS] = {0};
long long executionTime[NUM_THREADS] = {0};
long long cpuTime[NUM_THREADS] = {0};
long long beginTime[NUM_THREADS] = {0};
schedule_stat_t *schedules[NUM_THREADS] = {NULL};
long long schedules_size[NUM_THREADS] = {0};

/* A[SIZE][SIZE] X B[SIZE][SIZE] = C[SIZE][SIZE]
 * Let T(g, t) be thread 't' in group 'g'.
 * T(g, t) is responsible for multiplication :
 * A(rows)[(t-1)*SIZE -> (t*SIZE - 1)] X B(cols)[(g-1)*SIZE -> (g*SIZE - 1)] */

typedef struct matrix
{
	int m[SIZE][SIZE];

	int rows;
	int cols;
	unsigned int reserved[2];
} matrix_t;

typedef struct __uthread_arg
{
	matrix_t *_A, *_B, *_C;
	unsigned int reserved0;

	unsigned int tid;
	unsigned int gid;
	int start_row; /* start_row -> (start_row + PER_THREAD_ROWS) */
	int start_col; /* start_col -> (start_col + PER_GROUP_COLS) */
	int size;

} uthread_arg_t;

struct timeval tv1;

static void generate_matrix(matrix_t *mat, int val)
{

	int i, j;
	mat->rows = SIZE;
	mat->cols = SIZE;
	for (i = 0; i < mat->rows; i++)
		for (j = 0; j < mat->cols; j++)
		{
			mat->m[i][j] = val;
		}
	return;
}

static void print_matrix(matrix_t *mat)
{
	int i, j;

	for (i = 0; i < SIZE; i++)
	{
		for (j = 0; j < SIZE; j++)
			printf(" %d ", mat->m[i][j]);
		printf("\n");
	}

	return;
}

extern int uthread_create(uthread_t *, void *, void *, uthread_group_t, int credit);

static void *uthread_mulmat(void *p)
{
	int i, j, k;
	int start_row, end_row;
	int start_col, end_col;
	unsigned int cpuid;
	struct timeval tv2;

#define ptr ((uthread_arg_t *)p)

	i = 0;
	j = 0;
	k = 0;

	start_row = ptr->start_row;
	end_row = (ptr->start_row + PER_THREAD_ROWS);

#ifdef GT_GROUP_SPLIT
	start_col = ptr->start_col;
	end_col = (ptr->start_col + PER_THREAD_ROWS);
#else
	start_col = 0;
	end_col = SIZE;
#endif

#ifdef GT_THREADS
	cpuid = kthread_cpu_map[kthread_apic_id()]->cpuid;
	fprintf(stderr, "\nThread(id:%d, group:%d, cpu:%d) started", ptr->tid, ptr->gid, cpuid);
#else
	fprintf(stderr, "\nThread(id:%d, group:%d) started", ptr->tid, ptr->gid);
#endif

	for (i = start_row; i < end_row; i++)
		for (j = start_col; j < end_col; j++)
			for (k = 0; k < SIZE; k++)
				ptr->_C->m[i][j] += ptr->_A->m[i][k] * ptr->_B->m[k][j];

#ifdef GT_THREADS
	fprintf(stderr, "\nThread(id:%d, group:%d, cpu:%d) finished (TIME : %lu s and %lu us)",
			ptr->tid, ptr->gid, cpuid, (tv2.tv_sec - tv1.tv_sec), (tv2.tv_usec - tv1.tv_usec));
#else
	gettimeofday(&tv2, NULL);
	fprintf(stderr, "\nThread(id:%d, group:%d) finished (TIME : %lu s and %lu us)",
			ptr->tid, ptr->gid, (tv2.tv_sec - tv1.tv_sec), (tv2.tv_usec - tv1.tv_usec));
#endif

#undef ptr
	return 0;
}

static void *uthread_mulmat_custom(void *p)
{
	int i, j, k;
	int start_row, end_row;
	int start_col, end_col;
	int size;
	unsigned int cpuid;
	struct timeval tv2;

#define ptr ((uthread_arg_t *)p)

	i = 0;
	j = 0;
	k = 0;

	start_row = ptr->start_row;
	start_col = ptr->start_col;
	size = ptr->size;
	int repetitions = 1;
	if (size == 32) {
		repetitions = 8;
	} else if (size == 64) {
		repetitions = 4;
	} else if (size == 128) {
		repetitions = 2;
	} else {
		repetitions = 1;
	}
	for(int rep = 0; rep < repetitions; rep++) {
		for (i = start_row; i < size; i++)
		{
			for (j = start_col; j < size; j++)
			{
				for (k = 0; k < size; k++)
				{
					ptr->_C->m[i][j] += ptr->_A->m[i][k] * ptr->_B->m[k][j];
				}
			}
		}
		gt_yield();
	}
	struct timespec currTimeVirtual;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &currTimeVirtual);
	executionTime[ptr->tid] = ((currTimeVirtual.tv_sec * 1000000000) + currTimeVirtual.tv_nsec) / 1000;

#undef ptr
	return 0;
}

matrix_t A[4], B[4], C[4];

static void init_matrices()
{
	for (int i = 0; i < 4; i++)
	{
		generate_matrix(&A[i], 1);
		generate_matrix(&B[i], 1);
		generate_matrix(&C[i], 0);
	}

	return;
}

void parse_args(int argc, char *argv[])
{
	int inx;
	sched_policy = 0;

	for (inx = 0; inx < argc; inx++)
	{
		if (argv[inx][0] == '-')
		{
			if (!strcmp(&argv[inx][1], "lb"))
			{
				// TODO: add option of load balancing mechanism
				load_balance = 1;
				printf("enable load balancing\n");
			}
			else if (!strcmp(&argv[inx][1], "s"))
			{
				// TODO: add different types of scheduler
				inx++;
				if (!strcmp(&argv[inx][0], "0"))
				{
					printf("use priority scheduler\n");
				}
				else if (!strcmp(&argv[inx][0], "1"))
				{
					sched_policy = 1;
					printf("use credit scheduler\n");
				}
			}
		}
	}

	return;
}

void print_stats()
{

	// Print the time info in Markdown format
	printf("| Thread_Number | cpu_time(us) | wait_time(us) | exec_time(us)| begin_time(us)\n");
	printf("|:------:|:------:|:------:|:------:|:------:|\n");
	for (int i = 0; i < NUM_THREADS; i++)
	{
		printf("| %d | %lld| %lld | %lld | %lld |\n", i, cpuTime[i], waitTime[i], executionTime[i], beginTime[i]);
	}
	for (int i = 0; i < 4; i++)
	{
		for (int j = 0; j < 4; j++)
		{
			long long avg_cpu = 0;
			long long avg_wait = 0;
			long long avg_exec = 0;
			for (int k = 0; k < 8; k++)
			{
				avg_cpu += cpuTime[i * 32 + j * 8 + k];
				avg_wait += waitTime[i * 32 + j * 8 + k];
				avg_exec += executionTime[i * 32 + j * 8 + k];
			}
			avg_cpu /= 8;
			avg_wait /= 8;
			avg_exec /= 8;
			printf("Matrix Size: %d Credit Value: %d Average CPU Time: %10lld Average Wait Time: %10lld Average Execution Time: %10lld\n", mat_sizes[i], (j + 1) * 25, avg_cpu, avg_wait, avg_exec);
		}
	}
	// for(int i = 0; i < NUM_THREADS; i++) {
	// 	if(schedules[i]) {
	// 		printf("Thread %d had %lld schedules\n", i, schedules_size[i]);
	// 		for(int j = 0; j < schedules_size[i]; j++) {
	// 			printf("\tSchedule %d : difference(us): %ld, virtual difference(us): %ld\n", j, ((schedules[i][j].end.tv_sec - schedules[i][j].start.tv_sec) * 1000000 + (schedules[i][j].end.tv_usec - schedules[i][j].start.tv_usec)), ((schedules[i][j].end_virtual.tv_sec - schedules[i][j].start_virtual.tv_sec)* 1000000000 + (schedules[i][j].end_virtual.tv_nsec - schedules[i][j].start_virtual.tv_nsec))/1000);
	// 		}
	// 	}
	// }
	return;
}

uthread_arg_t uargs[NUM_THREADS];
uthread_t utids[NUM_THREADS];

int main(int argc, char *argv[])
{
	uthread_arg_t *uarg;
	int inx;

	parse_args(argc, argv);

	gt_scheduler_policy(sched_policy, load_balance);

	gtthread_app_init();

	init_matrices();

	gettimeofday(&tv1, NULL);

	// if (sched_policy == 1)
	// {

		// credits:{25, 50, 75, 100} X size: {32, 64, 128, 256} X 8
		for (int i = 0; i < 4; i++)
		{
			for (int j = 0; j < 4; j++)
			{
				for (int k = 0; k < 8; k++)
				{
					inx = i * 32 + j * 8 + k;
					uarg = &uargs[inx];
					uarg->_A = &A[i];
					uarg->_B = &B[i];
					uarg->_C = &C[i];

					uarg->tid = inx;
					uarg->gid = i;
					uarg->start_row = 0;
					uarg->start_col = 0;
					uarg->size = mat_sizes[i];
					if (sched_policy == 1)
					uthread_create(&utids[inx], uthread_mulmat_custom, uarg, uarg->gid, cred[j]);
					else 
					uthread_create(&utids[inx], uthread_mulmat_custom, uarg, uarg->gid, 100);

				}
			}
		}
// 	}
// 	else
// 	{
// 		for (inx = 0; inx < NUM_THREADS; inx++)
// 		{
// 			uarg = &uargs[inx];
// 			uarg->_A = &A[inx % 4];
// 			uarg->_B = &B[inx % 4];
// 			uarg->_C = &C[inx % 4];

// 			uarg->tid = inx;

// 			uarg->gid = (inx % NUM_GROUPS);

// 			uarg->start_row = (inx * PER_THREAD_ROWS);
// #ifdef GT_GROUP_SPLIT
// 			/* Wanted to split the columns by groups !!! */
// 			uarg->start_col = (uarg->gid * PER_GROUP_COLS);
// #endif

// 			uthread_create(&utids[inx], uthread_mulmat, uarg, uarg->gid, 100);
// 		}
// 	}

	gtthread_app_exit();

	print_stats();

	// print_matrix(&C);
	// fprintf(stderr, "********************************");
	return (0);
}
