/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "signal-handler.h"

#include <fcntl.h>
#include <io.h>
#include <windows.h>

#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>

#include <glib/gstdio.h>

#include "action-history.h"
#include "diagnostic-report.h"

namespace
{

HANDLE report = INVALID_HANDLE_VALUE;
int report_fd = -1;
gchar *report_path = nullptr;
std::atomic<bool> started{false};

// A killed process cannot run an exception filter. Keep a readable checkpoint
// on disk and replace its action history with the final history on a fault.
constexpr char header[] = "Geeqie crash report\nWindows session started\n"; // NOTRANSLATE: crash report diagnostic text
std::string settings;
std::string saved_history;
DWORD history_offset = sizeof(header) - 1;
std::atomic_flag writing = ATOMIC_FLAG_INIT;
static_assert(std::atomic<bool>::is_always_lock_free);

bool save_checkpoint(const std::string &snapshot)
{
	auto history = action_history_report();
	if (history == saved_history && snapshot == settings) return true;
	constexpr char fallback[] = "\nNo fatal exception was recorded. These are the last saved diagnostics.\n";
	const auto contents = snapshot.substr(0, 49152) + fallback + history;
	if (writing.test_and_set()) return false;
	DWORD written = 0;
	const bool success = !started.load() &&
	                     SetFilePointer(report, sizeof(header) - 1, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
	                     WriteFile(report, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr) &&
	                     written == contents.size() && SetEndOfFile(report);
	if (success)
		{
		history_offset = static_cast<DWORD>(sizeof(header) - 1 + written - history.size() - (sizeof(fallback) - 1));
		saved_history = std::move(history);
		}
	writing.clear();
	return success;
}

void write_text(const char *text)
{
	DWORD written;
	WriteFile(report, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
}

void write_hex(uintptr_t value)
{
	constexpr char digits[] = "0123456789abcdef";
	char buffer[2 * sizeof(value) + 1]{};
	for (size_t i = sizeof(buffer) - 1; i > 0; --i)
		{
		buffer[i - 1] = digits[value & 15];
		value >>= 4;
		}
	write_text(buffer);
	write_text("\n");
}

void write_frame(uintptr_t address)
{
	MEMORY_BASIC_INFORMATION memory{};
	if (VirtualQuery(reinterpret_cast<void *>(address), &memory, sizeof(memory)) && memory.Type == MEM_IMAGE)
		{
		wchar_t path[MAX_PATH];
		const DWORD length = GetModuleFileNameW(static_cast<HMODULE>(memory.AllocationBase), path, MAX_PATH);
		if (length && length < MAX_PATH)
			{
			DWORD start = length;
			while (start && path[start - 1] != L'\\') --start;
			char name[128]{};
			if (WideCharToMultiByte(CP_UTF8, 0, path + start, length - start, name, sizeof(name) - 1, nullptr, nullptr))
				{
				write_text(name);
				write_text("+0x");
				write_hex(address - reinterpret_cast<uintptr_t>(memory.AllocationBase));
				return;
				}
			}
		}
	write_text("0x");
	write_hex(address);
}

void write_stack(const CONTEXT *fault)
{
	write_text("\nStack trace (module offsets):\n");
#ifdef _M_X64
	CONTEXT context{};
	if (fault) context = *fault;
	else RtlCaptureContext(&context);
	for (int i = 0; i < 32 && context.Rip; ++i)
		{
		write_frame(context.Rip);
		DWORD64 base = 0;
		auto *entry = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
		if (!entry)
			{
			// Leaf functions can have just a return address on the stack.
			if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(context.Rsp),
			                       &context.Rip, sizeof(context.Rip), nullptr)) break;
			context.Rsp += sizeof(context.Rip);
			continue;
			}
		void *data = nullptr;
		DWORD64 frame = 0;
		RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, entry, &context, &data, &frame, nullptr);
		}
#else
	(void)fault;
	void *frames[32]{};
	const auto count = CaptureStackBackTrace(0, 32, frames, nullptr);
	for (unsigned i = 0; i < count; ++i) write_frame(reinterpret_cast<uintptr_t>(frames[i]));
#endif
}

void record_failure(const EXCEPTION_POINTERS *info)
{
	if (started.exchange(true)) return;
	action_history_freeze();
	// A fault can interrupt the main thread during a write. Never wait for it.
	if (writing.test_and_set()) return;
	SetFilePointer(report, history_offset, nullptr, FILE_BEGIN);
	write_text("\nGeeqie fatal error\n");
	write_text("Thread ID: 0x"); // NOTRANSLATE: crash report diagnostic text
	write_hex(GetCurrentThreadId());
	if (info)
		{
		const auto *exception = info->ExceptionRecord;
		write_text("Windows exception: 0x"); // NOTRANSLATE: crash report diagnostic text
		write_hex(exception->ExceptionCode);
		write_text("Instruction address: 0x"); // NOTRANSLATE: crash report diagnostic text
		write_hex(reinterpret_cast<uintptr_t>(exception->ExceptionAddress));
		if (exception->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && exception->NumberParameters >= 2)
			{
			const auto operation = exception->ExceptionInformation[0];
			write_text(operation == 8 ? "Execute address: 0x" : operation == 1 ? "Write address: 0x" : "Read address: 0x"); // NOTRANSLATE: crash report diagnostic text
			write_hex(exception->ExceptionInformation[1]);
			}
		}
	else
		{
		write_text("Signal: SIGABRT\n"); // NOTRANSLATE: crash report diagnostic text
		}

	action_history_write(report_fd);
	SetEndOfFile(report);
	FlushFileBuffers(report);
	// Preserve the basic report even if unwinding a damaged stack fails.
	if (info && info->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW) return;
	write_stack(info ? info->ContextRecord : nullptr);
	FlushFileBuffers(report);
}

LPTOP_LEVEL_EXCEPTION_FILTER previous_filter = nullptr;

LONG WINAPI unhandled_exception(EXCEPTION_POINTERS *info)
{
	record_failure(info);
	return previous_filter ? previous_filter(info) : EXCEPTION_CONTINUE_SEARCH;
}

void remove_unused_report()
{
	if (started.exchange(true)) return;
	_close(report_fd);
	g_unlink(report_path);
	g_clear_pointer(&report_path, g_free);
}

} // namespace

const char *signal_handler_report_path()
{
	return report_path;
}

bool signal_handler_set_snapshot(const std::string &snapshot)
{
	if (report_fd < 0 || started.load()) return false;
	if (!save_checkpoint(snapshot)) return false;
	settings = snapshot;
	return true;
}

void setup_sig_handler()
{
	if (report_fd >= 0) return;
	g_autofree gchar *directory = g_build_filename(g_get_user_cache_dir(), "geeqie", "crashes", nullptr);
	if (g_mkdir_with_parents(directory, 0700) != 0) return;
	g_autofree gchar *name = g_strdup_printf("geeqie-crash-%06x.txt", g_random_int() & 0xffffff);
	g_autofree gchar *path = g_build_filename(directory, name, nullptr);
	g_autofree gunichar2 *wide = g_utf8_to_utf16(path, -1, nullptr, nullptr, nullptr);
	if (!wide) return;
	report = CreateFileW(reinterpret_cast<LPCWSTR>(wide), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (report == INVALID_HANDLE_VALUE) return;
	report_fd = _open_osfhandle(reinterpret_cast<intptr_t>(report), _O_WRONLY | _O_BINARY);
	if (report_fd < 0)
		{
		CloseHandle(report);
		g_unlink(path);
		return;
		}
	report_path = g_steal_pointer(&path);
	std::atexit(remove_unused_report);
	write_text(header);
	previous_filter = SetUnhandledExceptionFilter(unhandled_exception);
	std::signal(SIGABRT, +[](int)
		{
		record_failure(nullptr);
		std::_Exit(128 + SIGABRT);
		});
	diagnostic_report_refresh();
	g_timeout_add_seconds(1, +[](gpointer) -> gboolean
		{
		diagnostic_report_refresh();
		save_checkpoint(settings);
		return G_SOURCE_CONTINUE;
		}, nullptr);
}
