#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_THREADPRIORITY_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_THREADPRIORITY_HPP

namespace AgcDriver {

enum class ThreadPriorityMode { Off, High, Realtime };

ThreadPriorityMode ParseThreadPriorityMode(const char* text);
void RaiseWorkerThreadPriority(const char* role);

}

#endif
