/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#if defined _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif // _WIN32

namespace Media::View {

[[nodiscard]] inline bool ViewerInputPending() {
#if defined _WIN32
	MSG message = {};
	const auto pending = [&](UINT first, UINT last) {
		return PeekMessageW(&message, nullptr, first, last, PM_NOREMOVE);
	};
	constexpr auto kButtons = MK_LBUTTON | MK_RBUTTON | MK_MBUTTON
		| MK_XBUTTON1 | MK_XBUTTON2;
	// A queued hover must neither starve enhancement nor mask a later click.
	return pending(WM_KEYFIRST, WM_KEYLAST)
		|| pending(WM_LBUTTONDOWN, WM_MOUSELAST)
		|| (pending(WM_MOUSEMOVE, WM_MOUSEMOVE) && (message.wParam & kButtons));
#else // _WIN32
	return false;
#endif // _WIN32
}

} // namespace Media::View
