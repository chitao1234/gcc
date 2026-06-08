/* Implementation of threads compatibility routines for libgcc2.  */

/* Copyright (C) 1999-2025 Free Software Foundation, Inc.

This file is part of GCC.

GCC is free software; you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free
Software Foundation; either version 3, or (at your option) any later
version.

GCC is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or
FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
for more details.

Under Section 7 of GPL version 3, you are granted additional
permissions described in the GCC Runtime Library Exception, version
3.1, as published by the Free Software Foundation.

You should have received a copy of the GNU General Public License and
a copy of the GCC Runtime Library Exception along with this program;
see the files COPYING3 and COPYING.RUNTIME respectively.  If not, see
<http://www.gnu.org/licenses/>.  */

/* This module is separate from the rest of the implementation because it
   contains the out-of-line Win32 condition variable support.  */

#include <errno.h>

#include "gthr-win32.h"

struct __gthr_win32_waiter
{
  struct __gthr_win32_waiter *prev;
  struct __gthr_win32_waiter *next;
  HANDLE event;
  int signaled;
};

struct __gthr_win32_cond_impl
{
  CRITICAL_SECTION lock;
  struct __gthr_win32_waiter *head;
  struct __gthr_win32_waiter *tail;
  unsigned int waiter_count;
};

/* The number of 100-nanoseconds between 1/1/1601 and 1/1/1970. */
#define FILETIME_1970 116444736000000000ULL

/* The number of 100-nanoseconds per second.  */
#define NSEC100_PER_SEC (1000000000ULL / 100)

/* The number of 100-nanoseconds per millisecond.  */
#define NSEC100_PER_MSEC (NSEC100_PER_SEC / 1000)

/* The ceiling division of X by Y.  */
#define CEIL_DIV(X, Y) (((X) + (Y) - 1) / (Y))

typedef void (WINAPI * __gthr_win32_get_system_time_as_file_time_fn)
  (LPFILETIME);

static void WINAPI
__gthr_win32_fallback_get_system_time_as_file_time (LPFILETIME lpSystemTimeAsFileTime)
{
  SYSTEMTIME st;

  GetSystemTime (&st);
  SystemTimeToFileTime (&st, lpSystemTimeAsFileTime);
}

static __gthr_win32_get_system_time_as_file_time_fn
__gthr_win32_get_system_time_as_file_time (void)
{
  static __gthr_win32_get_system_time_as_file_time_fn f;
  __gthr_win32_get_system_time_as_file_time_fn r
    = __atomic_load_n (&f, __ATOMIC_ACQUIRE);

  if (r)
    return r;

  HMODULE kernel32 = GetModuleHandleA ("kernel32.dll");
  if (kernel32)
    r = (__gthr_win32_get_system_time_as_file_time_fn)
      GetProcAddress (kernel32, "GetSystemTimeAsFileTime");
  if (!r)
    r = __gthr_win32_fallback_get_system_time_as_file_time;

  __atomic_store_n (&f, r, __ATOMIC_RELEASE);
  return r;
}

static DWORD
__gthr_win32_abs_to_rel_time (const __gthread_time_t *abs_time)
{
  union {
    ULONGLONG nsec100;
    FILETIME ft;
  } now;
  ULONGLONG abs_time_nsec100;

  /* The Windows epoch is 1/1/1601 while the Unix epoch is 1/1/1970.  */
  __gthr_win32_get_system_time_as_file_time () (&now.ft);
  now.nsec100 -= FILETIME_1970;

  abs_time_nsec100
    = (ULONGLONG) abs_time->tv_sec * NSEC100_PER_SEC
	+ CEIL_DIV (abs_time->tv_nsec, 100);

  if (abs_time_nsec100 < now.nsec100)
    return 0;

  return (DWORD) CEIL_DIV (abs_time_nsec100 - now.nsec100, NSEC100_PER_MSEC);
}

static struct __gthr_win32_cond_impl *
__gthr_win32_cond_impl_create (void)
{
  struct __gthr_win32_cond_impl *__impl
    = (struct __gthr_win32_cond_impl *) malloc (sizeof (*__impl));

  if (!__impl)
    return NULL;

  InitializeCriticalSection (&__impl->lock);
  __impl->head = NULL;
  __impl->tail = NULL;
  __impl->waiter_count = 0;
  return __impl;
}

static void
__gthr_win32_cond_impl_delete (struct __gthr_win32_cond_impl *__impl)
{
  DeleteCriticalSection (&__impl->lock);
  free (__impl);
}

static struct __gthr_win32_cond_impl *
__gthr_win32_cond_impl_get (__gthread_cond_t *__cond, int __create)
{
  struct __gthr_win32_cond_impl *__impl
    = (struct __gthr_win32_cond_impl *)
      __atomic_load_n (&__cond->Ptr, __ATOMIC_ACQUIRE);

  if (__impl || !__create)
    return __impl;

  __impl = __gthr_win32_cond_impl_create ();
  if (!__impl)
    return NULL;

  void *__expected = NULL;
  if (!__atomic_compare_exchange_n (&__cond->Ptr, &__expected, __impl, 0,
				    __ATOMIC_RELEASE, __ATOMIC_ACQUIRE))
    {
      __gthr_win32_cond_impl_delete (__impl);
      __impl = (struct __gthr_win32_cond_impl *) __expected;
    }

  return __impl;
}

static void
__gthr_win32_cond_unlink_waiter (struct __gthr_win32_cond_impl *__impl,
				 struct __gthr_win32_waiter *__waiter)
{
  if (__waiter->prev)
    __waiter->prev->next = __waiter->next;
  else
    __impl->head = __waiter->next;

  if (__waiter->next)
    __waiter->next->prev = __waiter->prev;
  else
    __impl->tail = __waiter->prev;

  __waiter->prev = NULL;
  __waiter->next = NULL;
}

static int
__gthr_win32_cond_wait_common (__gthread_cond_t *__cond,
			       __gthread_mutex_t *__mutex,
			       DWORD __timeout)
{
  struct __gthr_win32_cond_impl *__impl
    = __gthr_win32_cond_impl_get (__cond, 1);
  struct __gthr_win32_waiter __waiter;
  DWORD __wait_status;
  int __status = 0;

  if (!__impl)
    return ERROR_NOT_ENOUGH_MEMORY;

  __waiter.prev = NULL;
  __waiter.next = NULL;
  __waiter.signaled = 0;
  __waiter.event = CreateEvent (NULL, FALSE, FALSE, NULL);
  if (!__waiter.event)
    return (int) GetLastError ();

  EnterCriticalSection (&__impl->lock);
  __waiter.prev = __impl->tail;
  if (__impl->tail)
    __impl->tail->next = &__waiter;
  else
    __impl->head = &__waiter;
  __impl->tail = &__waiter;
  ++__impl->waiter_count;
  LeaveCriticalSection (&__impl->lock);

  LeaveCriticalSection ((LPCRITICAL_SECTION) __mutex);
  __wait_status = WaitForSingleObject (__waiter.event, __timeout);

  EnterCriticalSection (&__impl->lock);
  if (!__waiter.signaled)
    {
      if (__waiter.prev || __waiter.next || __impl->head == &__waiter)
	__gthr_win32_cond_unlink_waiter (__impl, &__waiter);

      if (__wait_status == WAIT_TIMEOUT)
	__status = ERROR_TIMEOUT;
      else if (__wait_status != WAIT_OBJECT_0)
	__status = (__wait_status == WAIT_FAILED
		    ? (int) GetLastError ()
		    : (int) __wait_status);
    }
  --__impl->waiter_count;
  LeaveCriticalSection (&__impl->lock);

  EnterCriticalSection ((LPCRITICAL_SECTION) __mutex);
  CloseHandle (__waiter.event);
  return __status;
}

void
__gthr_win32_cond_init_function (__gthread_cond_t *__cond)
{
  if (!__gthr_win32_cond_impl_get (__cond, 1))
    abort ();
}

int
__gthr_win32_cond_destroy (__gthread_cond_t *__cond)
{
  struct __gthr_win32_cond_impl *__impl
    = (struct __gthr_win32_cond_impl *)
      __atomic_load_n (&__cond->Ptr, __ATOMIC_ACQUIRE);

  if (!__impl)
    return 0;

  EnterCriticalSection (&__impl->lock);
  if (__impl->waiter_count != 0 || __impl->head != NULL)
    {
      LeaveCriticalSection (&__impl->lock);
      return EBUSY;
    }
  LeaveCriticalSection (&__impl->lock);

  void *__expected = __impl;
  if (!__atomic_compare_exchange_n (&__cond->Ptr, &__expected, NULL, 0,
				    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return EBUSY;

  __gthr_win32_cond_impl_delete (__impl);
  return 0;
}

int
__gthr_win32_cond_signal (__gthread_cond_t *__cond)
{
  struct __gthr_win32_cond_impl *__impl
    = __gthr_win32_cond_impl_get (__cond, 0);
  struct __gthr_win32_waiter *__waiter;
  int __status = 0;

  if (!__impl)
    return 0;

  EnterCriticalSection (&__impl->lock);
  __waiter = __impl->head;
  if (__waiter)
    {
      __gthr_win32_cond_unlink_waiter (__impl, __waiter);
      __waiter->signaled = 1;
      if (!SetEvent (__waiter->event))
	__status = (int) GetLastError ();
    }
  LeaveCriticalSection (&__impl->lock);

  return __status;
}

int
__gthr_win32_cond_broadcast (__gthread_cond_t *__cond)
{
  struct __gthr_win32_cond_impl *__impl
    = __gthr_win32_cond_impl_get (__cond, 0);
  struct __gthr_win32_waiter *__waiter;
  int __status = 0;

  if (!__impl)
    return 0;

  EnterCriticalSection (&__impl->lock);
  while ((__waiter = __impl->head) != NULL)
    {
      __gthr_win32_cond_unlink_waiter (__impl, __waiter);
      __waiter->signaled = 1;
      if (!SetEvent (__waiter->event) && __status == 0)
	__status = (int) GetLastError ();
    }
  LeaveCriticalSection (&__impl->lock);

  return __status;
}

int
__gthr_win32_cond_wait (__gthread_cond_t *__cond, __gthread_mutex_t *__mutex)
{
  return __gthr_win32_cond_wait_common (__cond, __mutex, INFINITE);
}

int
__gthr_win32_cond_timedwait (__gthread_cond_t *__cond,
			     __gthread_mutex_t *__mutex,
			     const __gthread_time_t *__abs_time)
{
  return __gthr_win32_cond_wait_common (__cond, __mutex,
					__gthr_win32_abs_to_rel_time
					  (__abs_time));
}
