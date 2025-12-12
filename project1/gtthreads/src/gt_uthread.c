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

#include "gt_include.h"
/**********************************************************************/
/** DECLARATIONS **/
/**********************************************************************/

#define MILLION 1000000
#define NUM_THREADS 128

/**********************************************************************/
/* kthread runqueue and env */

/* XXX: should be the apic-id */
#define KTHREAD_CUR_ID	0

/**********************************************************************/
/* uthread scheduling */
static void uthread_context_func(int);
static int uthread_init(uthread_struct_t *u_new);

/**********************************************************************/
/* uthread creation */
#define UTHREAD_DEFAULT_SSIZE (16 * 1024)

extern int uthread_create(uthread_t *u_tid, int (*u_func)(void *), void *u_arg, uthread_group_t u_gid, int credit);

/**********************************************************************/
/** DEFNITIONS **/
/**********************************************************************/

int SCHEDULE_POLICY;
int LOAD_BALANCER;

extern void gt_scheduler_policy(int policy, int balance) {
	SCHEDULE_POLICY = policy;
	LOAD_BALANCER = balance;
	
	printf("Scheduler: %d, load balance: %d\n", SCHEDULE_POLICY, LOAD_BALANCER);
}

/**********************************************************************/
/* uthread scheduling */

extern void gt_yield() {
#ifdef DEBUG
	kthread_context_t *k_ctx;
	kthread_runqueue_t *kthread_runq;
	uthread_struct_t *u_obj;

	k_ctx = kthread_cpu_map[kthread_apic_id()];
	kthread_runq = &(k_ctx->krunqueue);

	u_obj = kthread_runq->cur_uthread;
	struct timespec currTimeVirtual, lastTimeVirtual;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &currTimeVirtual);
	lastTimeVirtual = u_obj->credits.last_time_scheduled_virtual;
	
	long long schedule_time = ((currTimeVirtual.tv_sec - lastTimeVirtual.tv_sec)* MILLION * 1000 + (currTimeVirtual.tv_nsec - lastTimeVirtual.tv_nsec))/1000;
	
	long long credits_used_proportional = (long long)((schedule_time-1)/1000 + 1); // round up to next msec
	printf("Thread (%d) scheduled for :%lld usecs, credits used: %lld, remaining credits: %lld\n", u_obj->uthread_tid, schedule_time, credits_used_proportional, u_obj->credits.curr_credit - credits_used_proportional);
#endif
	uthread_schedule(&sched_find_best_uthread);
}

/* Assumes that the caller has disabled vtalrm and sigusr1 signals */
/* uthread_init will be using */
static int uthread_init(uthread_struct_t *u_new)
{
	stack_t oldstack;
	sigset_t set, oldset;
	struct sigaction act, oldact;

	gt_spin_lock(&(ksched_shared_info.uthread_init_lock));

	/* Register a signal(SIGUSR2) for alternate stack */
	act.sa_handler = uthread_context_func;
	act.sa_flags = (SA_ONSTACK | SA_RESTART);
	if(sigaction(SIGUSR2,&act,&oldact))
	{
		fprintf(stderr, "uthread sigusr2 install failed !!");
		return -1;
	}

	/* Install alternate signal stack (for SIGUSR2) */
	if(sigaltstack(&(u_new->uthread_stack), &oldstack))
	{
		fprintf(stderr, "uthread sigaltstack install failed.");
		return -1;
	}

	/* Unblock the signal(SIGUSR2) */
	sigemptyset(&set);
	sigaddset(&set, SIGUSR2);
	sigprocmask(SIG_UNBLOCK, &set, &oldset);

	/* SIGUSR2 handler expects kthread_runq->cur_uthread
	 * to point to the newly created thread. We will temporarily
	 * change cur_uthread, before entering the synchronous call
	 * to SIGUSR2. */

	/* kthread_runq is made to point to this new thread
	 * in the caller. Raise the signal(SIGUSR2) synchronously */
#if 0
	raise(SIGUSR2);
#endif
	syscall(__NR_tkill, kthread_cpu_map[kthread_apic_id()]->tid, SIGUSR2);

	/* Block the signal(SIGUSR2) */
	sigemptyset(&set);
	sigaddset(&set, SIGUSR2);
	sigprocmask(SIG_BLOCK, &set, &oldset);
	if(sigaction(SIGUSR2,&oldact,NULL))
	{
		fprintf(stderr, "uthread sigusr2 revert failed !!");
		return -1;
	}

	/* Disable the stack for signal(SIGUSR2) handling */
	u_new->uthread_stack.ss_flags = SS_DISABLE;

	/* Restore the old stack/signal handling */
	if(sigaltstack(&oldstack, NULL))
	{
		fprintf(stderr, "uthread sigaltstack revert failed.");
		return -1;
	}
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &(u_new->credits.start_time_virtual));
	gt_spin_unlock(&(ksched_shared_info.uthread_init_lock));
	return 0;
}

void collect_stats(uthread_struct_t *u) {
	cpuTime[u->uthread_tid] = u->credits.exec_time_usecs;
	beginTime[u->uthread_tid] = ((u->credits.start_time_virtual.tv_sec * MILLION * 1000) + u->credits.start_time_virtual.tv_nsec) / 1000;
	executionTime[u->uthread_tid] -= beginTime[u->uthread_tid];
	waitTime[u->uthread_tid] = executionTime[u->uthread_tid] - cpuTime[u->uthread_tid];

	schedule_stat_t *sched = (schedule_stat_t*)malloc(sizeof(schedule_stat_t)*u->credits.total_schedules);
	schedule_stat_t *curr = u->credits.schedule_stat_start;
	schedule_stat_t *next = NULL;
	int i = 0;
	while(curr) {
		sched[i].start = curr->start;
		sched[i].end = curr->end;
		sched[i].start_virtual = curr->start_virtual;
		sched[i].end_virtual = curr->end_virtual;
		i++;
		next = curr->next;
		free(curr);
		curr = next;
	}
	schedules[u->uthread_tid] = sched;
	schedules_size[u->uthread_tid] = u->credits.total_schedules;

	return;
}

void insert_stat(credit_t* cred, struct timeval end, struct timespec endVirtual) {
	schedule_stat_t *new = (schedule_stat_t*)malloc(sizeof(schedule_stat_t));
	new->start = cred->last_time_shceduled;
	new->start_virtual = cred->last_time_scheduled_virtual;
	new->end = end;
	new->end_virtual = endVirtual;
	new->next = NULL;
	if(!(cred->schedule_stat_start)) {
		cred->schedule_stat_start = new;
	} else {
		cred->schedule_stat_end->next = new;
	}
	cred->schedule_stat_end = new;
	cred->total_schedules++;
}

extern void uthread_schedule(uthread_struct_t * (*kthread_best_sched_uthread)(kthread_runqueue_t *))
{
	kthread_context_t *k_ctx;
	kthread_runqueue_t *kthread_runq;
	uthread_struct_t *u_obj;

	/* Signals used for cpu_thread scheduling */
	kthread_block_signal(SIGVTALRM);
	kthread_block_signal(SIGUSR1);

#if 0
	fprintf(stderr, "uthread_schedule invoked !!\n");
#endif

	k_ctx = kthread_cpu_map[kthread_apic_id()];
	kthread_runq = &(k_ctx->krunqueue);

	if((u_obj = kthread_runq->cur_uthread))
	{
		// updating stats of the u_obj
		struct timeval currTime, lastTime;
		struct timespec currTimeVirtual, lastTimeVirtual;
		gettimeofday(&currTime, NULL);
		clock_gettime(CLOCK_THREAD_CPUTIME_ID, &currTimeVirtual);
		lastTime = u_obj->credits.last_time_shceduled;
		lastTimeVirtual = u_obj->credits.last_time_scheduled_virtual;
		
		// u_obj->credits.exec_time_usecs += ((currTime.tv_sec * MILLION) + currTime.tv_usec) - ((lastTime.tv_sec * MILLION) + lastTime.tv_usec);
		long long schedule_time = ((currTimeVirtual.tv_sec - lastTimeVirtual.tv_sec)* MILLION * 1000 + (currTimeVirtual.tv_nsec - lastTimeVirtual.tv_nsec))/1000;
		u_obj->credits.exec_time_usecs += schedule_time;
		
		long long credits_used_proportional = (long long)((schedule_time-1)/1000 + 1); // round up to next msec
		// printf("Thread scheduled for :%lld usecs, credits used: %lld\n", schedule_time, credits_used_proportional);
		
		u_obj->credits.curr_credit -= credits_used_proportional;
		insert_stat(&(u_obj->credits), currTime, currTimeVirtual);

		/*Go through the runq and schedule the next thread to run */
		kthread_runq->cur_uthread = NULL;

		if(u_obj->uthread_state & (UTHREAD_DONE | UTHREAD_CANCELLED))
		{
			/* XXX: Inserting uthread into zombie queue is causing improper
			* cleanup/exit of uthread (core dump) */
			uthread_head_t * kthread_zhead = &(kthread_runq->zombie_uthreads);
			gt_spin_lock(&(kthread_runq->kthread_runqlock));
			kthread_runq->kthread_runqlock.holder = 0x01;
			collect_stats(u_obj);
			TAILQ_INSERT_TAIL(kthread_zhead, u_obj, uthread_runq);
			gt_spin_unlock(&(kthread_runq->kthread_runqlock));

			{
				ksched_shared_info_t *ksched_info = &ksched_shared_info;	
				gt_spin_lock(&ksched_info->ksched_lock);
				ksched_info->kthread_cur_uthreads--;
				gt_spin_unlock(&ksched_info->ksched_lock);
			}
		}
		else
		{
			u_obj->uthread_state = UTHREAD_RUNNABLE;
			if (SCHEDULE_POLICY == 0) {
				/* XXX: Apply uthread_group_penalty before insertion */
				add_to_runqueue(kthread_runq->expires_runq, &(kthread_runq->kthread_runqlock), u_obj);
			} else if(SCHEDULE_POLICY == 1){
				// write code to change the prioirity level of the uobj and insert to expire queue if credits = 0
				if (u_obj->credits.curr_credit > 0) {
					add_to_runqueue(kthread_runq->active_runq, &(kthread_runq->kthread_runqlock), u_obj);
				}
				else {
					u_obj->credits.curr_credit = u_obj->credits.base_credit;
					add_to_runqueue(kthread_runq->expires_runq, &(kthread_runq->kthread_runqlock), u_obj);
				}
			}
			/* XXX: Save the context (signal mask not saved) */
			if(sigsetjmp(u_obj->uthread_env, 0))
				// kthread_unblock_signal(SIGVTALRM);
				// kthread_unblock_signal(SIGUSR1);
				return;
		}
	}

	/* kthread_best_sched_uthread acquires kthread_runqlock. Dont lock it up when calling the function. */
	if(!(u_obj = kthread_best_sched_uthread(kthread_runq)))
	{
		// schedule thread from some other kthread
		kthread_context_t *tmp;
		if(LOAD_BALANCER) {
			for (int i = 0; i < GT_MAX_KTHREADS; i++)
			{
				tmp = kthread_cpu_map[i];
				if (tmp && (tmp != k_ctx))
				{
					if (tmp->kthread_flags & KTHREAD_DONE)
						continue;
					if (u_obj = kthread_best_sched_uthread(&(tmp->krunqueue)))
					{
						add_to_runqueue(k_ctx->krunqueue.active_runq, &(k_ctx->krunqueue.kthread_runqlock), u_obj);
#ifdef DEBUG
						printf("Moving thread (%d) from kthread (%d) to kthread (%d) with credits: %d\n", u_obj->uthread_tid, tmp->cpu_apic_id, k_ctx->cpu_apic_id, u_obj->credits.curr_credit);
#endif
						break;
					}
				}
			}
		}
		/* Done executing all uthreads. Return to main */
		/* XXX: We can actually get rid of KTHREAD_DONE flag */
		if(ksched_shared_info.kthread_tot_uthreads && !ksched_shared_info.kthread_cur_uthreads)
		{
			fprintf(stderr, "Quitting kthread (%d)\n", k_ctx->cpuid);
			k_ctx->kthread_flags |= KTHREAD_DONE;
		}

		siglongjmp(k_ctx->kthread_env, 1);
		return;
	}

	kthread_runq->cur_uthread = u_obj;
	if((u_obj->uthread_state == UTHREAD_INIT) && (uthread_init(u_obj)))
	{
		fprintf(stderr, "uthread_init failed on kthread(%d)\n", k_ctx->cpuid);
		// kthread_unblock_signal(SIGVTALRM);
		// kthread_unblock_signal(SIGUSR1);
		// kthread_install_sighandler(SIGVTALRM, k_ctx-> kthread_sched_timer);
  		// kthread_install_sighandler(SIGUSR1, k_ctx-> kthread_sched_relay);
		exit(0);
	}

	u_obj->uthread_state = UTHREAD_RUNNING;
	gettimeofday(&(u_obj->credits.last_time_shceduled), NULL);
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &(u_obj->credits.last_time_scheduled_virtual));
	kthread_init_vtalrm_timeslice();

	/* Re-install the scheduling signal handlers */
	kthread_install_sighandler(SIGVTALRM, k_ctx->kthread_sched_timer);
	kthread_install_sighandler(SIGUSR1, k_ctx->kthread_sched_relay);
	/* Jump to the selected uthread context */
	siglongjmp(u_obj->uthread_env, 1);

	return;
}

// same
/* For uthreads, we obtain a seperate stack by registering an alternate
 * stack for SIGUSR2 signal. Once the context is saved, we turn this 
 * into a regular stack for uthread (by using SS_DISABLE). */
static void uthread_context_func(int signo)
{
	uthread_struct_t *cur_uthread;
	kthread_runqueue_t *kthread_runq;

	kthread_runq = &(kthread_cpu_map[kthread_apic_id()]->krunqueue);

	// printf("..... uthread_context_func .....\n");
	/* kthread->cur_uthread points to newly created uthread */
	if(!sigsetjmp(kthread_runq->cur_uthread->uthread_env,0))
	{
		/* In UTHREAD_INIT : saves the context and returns.
		 * Otherwise, continues execution. */
		/* DONT USE any locks here !! */
		assert(kthread_runq->cur_uthread->uthread_state == UTHREAD_INIT);
		kthread_runq->cur_uthread->uthread_state = UTHREAD_RUNNABLE;
		return;
	}

	/* UTHREAD_RUNNING : siglongjmp was executed. */
	cur_uthread = kthread_runq->cur_uthread;
	assert(cur_uthread->uthread_state == UTHREAD_RUNNING);
	/* Execute the uthread task */
	cur_uthread->uthread_func(cur_uthread->uthread_arg);
	cur_uthread->uthread_state = UTHREAD_DONE;

	uthread_schedule(&sched_find_best_uthread);
	return;
}

/**********************************************************************/
/* uthread creation */

extern kthread_runqueue_t *ksched_find_target(uthread_struct_t *);

// same
extern int uthread_create(uthread_t *u_tid, int (*u_func)(void *), void *u_arg, uthread_group_t u_gid, int credit)
{
	kthread_runqueue_t *kthread_runq;
	uthread_struct_t *u_new;

	/* Signals used for cpu_thread scheduling */
	kthread_block_signal(SIGVTALRM);
	kthread_block_signal(SIGUSR1);

	/* create a new uthread structure and fill it */
	if(!(u_new = (uthread_struct_t *)MALLOCZ_SAFE(sizeof(uthread_struct_t))))
	{
		fprintf(stderr, "uthread mem alloc failure !!");
		exit(0);
	}

	u_new->uthread_state = UTHREAD_INIT;
	u_new->uthread_priority = DEFAULT_UTHREAD_PRIORITY;
	u_new->uthread_gid = u_gid;
	u_new->uthread_func = u_func;
	u_new->uthread_arg = u_arg;
	u_new->credits.base_credit = ((u_gid % 4) + 1) * 25;
	u_new->credits.curr_credit = credit;
	u_new->credits.exec_time_usecs = 0;
	u_new->credits.schedule_stat_start = NULL;
	u_new->credits.schedule_stat_end = NULL;
	u_new->credits.total_schedules = 0;

	/* Allocate new stack for uthread */
	u_new->uthread_stack.ss_flags = 0; /* Stack enabled for signal handling */
	if(!(u_new->uthread_stack.ss_sp = (void *)MALLOC_SAFE(UTHREAD_DEFAULT_SSIZE)))
	{
		fprintf(stderr, "uthread stack mem alloc failure !!");
		return -1;
	}
	u_new->uthread_stack.ss_size = UTHREAD_DEFAULT_SSIZE;

	{
		ksched_shared_info_t *ksched_info = &ksched_shared_info;

		gt_spin_lock(&ksched_info->ksched_lock);
		u_new->uthread_tid = ksched_info->kthread_tot_uthreads++;
		ksched_info->kthread_cur_uthreads++;
		gt_spin_unlock(&ksched_info->ksched_lock);
	}

	/* XXX: ksched_find_target should be a function pointer */
	kthread_runq = ksched_find_target(u_new);

	*u_tid = u_new->uthread_tid;
	/* Queue the uthread for target-cpu. Let target-cpu take care of initialization. */
	add_to_runqueue(kthread_runq->active_runq, &(kthread_runq->kthread_runqlock), u_new);


	/* WARNING : DONOT USE u_new WITHOUT A LOCK, ONCE IT IS ENQUEUED. */

	/* Resume with the old thread (with all signals enabled) */
	kthread_unblock_signal(SIGVTALRM);
	kthread_unblock_signal(SIGUSR1);

	return 0;
}

#if 0
/**********************************************************************/
kthread_runqueue_t kthread_runqueue;
kthread_runqueue_t *kthread_runq = &kthread_runqueue;
sigjmp_buf kthread_env;

/* Main Test */
typedef struct uthread_arg
{
	int num1;
	int num2;
	int num3;
	int num4;	
} uthread_arg_t;

#define NUM_THREADS 10
static int func(void *arg);

int main()
{
	uthread_struct_t *uthread;
	uthread_t u_tid;
	uthread_arg_t *uarg;

	int inx;

	/* XXX: Put this lock in kthread_shared_info_t */
	gt_spinlock_init(&uthread_group_penalty_lock);

	/* spin locks are initialized internally */
	kthread_init_runqueue(kthread_runq);

	for(inx=0; inx<NUM_THREADS; inx++)
	{
		uarg = (uthread_arg_t *)MALLOC_SAFE(sizeof(uthread_arg_t));
		uarg->num1 = inx;
		uarg->num2 = 0x33;
		uarg->num3 = 0x55;
		uarg->num4 = 0x77;
		uthread_create(&u_tid, func, uarg, (inx % MAX_UTHREAD_GROUPS));
	}

	kthread_init_vtalrm_timeslice();
	kthread_install_sighandler(SIGVTALRM, kthread_sched_vtalrm_handler);
	if(sigsetjmp(kthread_env, 0) > 0)
	{
		/* XXX: (TODO) : uthread cleanup */
		exit(0);
	}

	uthread_schedule(&ksched_priority);
	return(0);
}

static int func(void *arg)
{
	unsigned int count;
#define u_info ((uthread_arg_t *)arg)
	printf("Thread %d created\n", u_info->num1);
	count = 0;
	while(count <= 0xffffff)
	{
		if(!(count % 5000000))
			printf("uthread(%d) => count : %d\n", u_info->num1, count);
		count++;
	}
#undef u_info
	return 0;
}
#endif
