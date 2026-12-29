# SPDX-License-Identifier: AGPL-3.0-only
# SPDX-FileCopyrightText: 2026 CYD32 contributors
# Extract the StopWatch short-A handler so the host test runs the real code.
file(READ "${SOURCE}" content)
string(FIND "${content}" "if (hw::btnAClicked())" start)
string(FIND "${content}" "if (hw::btnBClicked()) doSelect();" end)
if(start LESS 0 OR end LESS 0 OR end LESS_EQUAL start)
  message(FATAL_ERROR "StopWatch short-A handler not found")
endif()
math(EXPR length "${end} - ${start}")
string(SUBSTRING "${content}" ${start} ${length} block)
set(old "")
if(EXISTS "${OUTPUT}")
  file(READ "${OUTPUT}" old)
endif()
if(NOT old STREQUAL block)
  file(WRITE "${OUTPUT}" "${block}")
endif()
