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

/* Get the out-of-line version of the inline routines.  */

#define __GTHREAD_WIN32_ACTIVE_P() 1
#define __GTHREAD_WIN32_INLINE

#define __gthread_detach __gthr_win32_detach
#define __gthread_equal __gthr_win32_equal
#define __gthread_yield __gthr_win32_yield
#define __gthread_once __gthr_win32_once
#define __gthread_key_create __gthr_win32_key_create
#define __gthread_key_delete __gthr_win32_key_delete
#define __gthread_getspecific __gthr_win32_getspecific
#define __gthread_setspecific __gthr_win32_setspecific
#define __gthread_mutex_init_function __gthr_win32_mutex_init_function
#define __gthread_mutex_destroy __gthr_win32_mutex_destroy
#define __gthread_mutex_lock __gthr_win32_mutex_lock
#define __gthread_mutex_trylock __gthr_win32_mutex_trylock
#define __gthread_mutex_unlock __gthr_win32_mutex_unlock
#define __gthread_recursive_mutex_trylock __gthr_win32_recursive_mutex_trylock

#include "gthr-win32.h"

/* Check the sizes of the local version of the Win32 types.  */

#define CHECK_SIZE_OF(TYPE) \
  typedef int assertion[sizeof(__gthr_win32_##TYPE) == sizeof(TYPE) ? 1 : -1];

CHECK_SIZE_OF (DWORD)
CHECK_SIZE_OF (HANDLE)
CHECK_SIZE_OF (CRITICAL_SECTION)

typedef DWORD (WINAPI * __gthr_win32_get_thread_id_fn) (HANDLE);
typedef LONG (WINAPI * __gthr_win32_nt_query_information_thread_fn)
  (HANDLE, LONG, PVOID, ULONG, PULONG);

typedef struct
{
  LONG ExitStatus;
  PVOID TebBaseAddress;
  struct
  {
    HANDLE UniqueProcess;
    HANDLE UniqueThread;
  } ClientId;
  ULONG_PTR AffinityMask;
  LONG Priority;
  LONG BasePriority;
} __gthr_win32_THREAD_BASIC_INFORMATION;

#define __GTHR_WIN32_THREAD_BASIC_INFORMATION 0

static __gthread_once_t __gthr_win32_thread_id_once = __GTHREAD_ONCE_INIT;
static __gthr_win32_get_thread_id_fn __gthr_win32_get_thread_id_f;
static __gthr_win32_nt_query_information_thread_fn
  __gthr_win32_nt_query_information_thread_f;

static void
__gthr_win32_thread_id_init (void)
{
  HMODULE __kernel32 = GetModuleHandleA ("kernel32.dll");
  HMODULE __ntdll = GetModuleHandleA ("ntdll.dll");

  /* GetThreadId is only available on Vista and later.  Fall back to
     NtQueryInformationThread (ThreadBasicInformation) on XP.  */
  if (__kernel32)
    __gthr_win32_get_thread_id_f =
      (__gthr_win32_get_thread_id_fn)
      GetProcAddress (__kernel32, "GetThreadId");
  if (__ntdll)
    __gthr_win32_nt_query_information_thread_f =
      (__gthr_win32_nt_query_information_thread_fn)
      GetProcAddress (__ntdll, "NtQueryInformationThread");
}

__gthr_win32_DWORD
__gthr_win32_get_thread_id (__gthread_t __thr)
{
  if (!__thr)
    return 0;

  __gthread_once (&__gthr_win32_thread_id_once, __gthr_win32_thread_id_init);

  if (__gthr_win32_get_thread_id_f)
    return __gthr_win32_get_thread_id_f ((HANDLE) __thr);

  if (__gthr_win32_nt_query_information_thread_f)
    {
      __gthr_win32_THREAD_BASIC_INFORMATION __info;
      LONG __status
	= __gthr_win32_nt_query_information_thread_f
	    ((HANDLE) __thr, __GTHR_WIN32_THREAD_BASIC_INFORMATION,
	     &__info, sizeof (__info), NULL);
      if (__status >= 0)
	return (__gthr_win32_DWORD) (ULONG_PTR) __info.ClientId.UniqueThread;
    }

  return 0;
}
