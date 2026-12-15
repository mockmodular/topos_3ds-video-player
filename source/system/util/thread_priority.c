#include "3ds.h"

#include "system/util/thread_types.h"

/* Exported by the bundled libctru_custom; identify APT by its entry point. */
extern void aptEventHandler(void* arg);
extern Thread __real_threadCreate(ThreadFunc entrypoint, void* arg, size_t stack_size,
	int prio, int core_id, bool detached);
Thread __wrap_threadCreate(ThreadFunc entrypoint, void* arg, size_t stack_size,
	int prio, int core_id, bool detached);

Thread __wrap_threadCreate(ThreadFunc entrypoint, void* arg, size_t stack_size,
	int prio, int core_id, bool detached)
{
	if(entrypoint == aptEventHandler)
		prio = DEF_THREAD_PRIORITY_APT_EVENT;

	return __real_threadCreate(entrypoint, arg, stack_size, prio, core_id, detached);
}
