/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <string>
#include <wtypes.h>

#ifdef FISHGRAM_BETA_IDENTITY
#include <QtCore/QString>
#endif // FISHGRAM_BETA_IDENTITY

namespace Platform {

[[nodiscard]] bool WriteShellLinkFile(
	const std::wstring &shortcutPath,
	const std::wstring &executablePath,
	const std::wstring &arguments,
	const std::wstring &workingDirectory,
	const std::wstring &appUserModelId,
	const CLSID &toastActivator);

#ifdef FISHGRAM_BETA_IDENTITY
void RegisterBetaUrlSchemes(
	const QString &executable,
	const QString &arguments);
#endif // FISHGRAM_BETA_IDENTITY

} // namespace Platform
