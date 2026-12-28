#pragma once
#include <errno.h>
#include <ciel/desktop.h>
#include <ciel/session.h>
#include <ciel/syscall.h>
#include "../libciel/arch/x86/invoke.h"

int __result(int result) __attribute__((visibility("hidden")));
