#pragma once

#include <crtdbg.h>
#include <stdlib.h>

namespace {

struct SilenceAssertDialog {
	SilenceAssertDialog() {
		_CrtSetReportMode(
			_CRT_ASSERT,
			_CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
		_CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
		_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	}
};

const SilenceAssertDialog silenceAssertDialog;

} // namespace
