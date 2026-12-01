#pragma once

// Debug log (--log <file>); a no-op otherwise. Safe to call from any thread.
void Log(const char* fmt, ...);
bool LogEnabled();
