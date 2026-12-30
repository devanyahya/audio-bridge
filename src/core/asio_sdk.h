// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// The one way to include the ASIO SDK here: iasiodrv.h wants the COM headers
// before it and has no include guard of its own.

#pragma once

#include <windows.h>
#include <objbase.h>

#include "common/iasiodrv.h"
