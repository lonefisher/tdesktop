/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "platform/win/windows_shell_identity.h"

#ifdef FISHGRAM_BETA_IDENTITY
#include "platform/win/windows_app_user_model_identity.h"
#include "base/platform/base_platform_url_scheme.h"

#include <QtCore/QDir>
#endif // FISHGRAM_BETA_IDENTITY

#ifndef Q_OS_WIN
#include <windows.h>
#endif // !Q_OS_WIN

#include <Shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Platform {
namespace {

const CLSID kShellLinkClsid = {
	0x00021401,
	0x0000,
	0x0000,
	{ 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 },
};

const PROPERTYKEY kAppUserModelId = {
	{ 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } },
	5,
};
const PROPERTYKEY kAppUserModelStartPinOption = {
	{ 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } },
	12,
};
const PROPERTYKEY kAppUserModelToastActivator = {
	{ 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } },
	26,
};

struct Held {
	IUnknown *value = nullptr;

	~Held() {
		if (value) {
			value->Release();
		}
	}
};

#ifdef FISHGRAM_BETA_IDENTITY

struct SavedValue {
	bool present = false;
	std::wstring text;
};

struct SavedProtocol {
	SavedValue description;
	SavedValue urlProtocol;
	SavedValue icon;
	SavedValue command;
};

[[nodiscard]] std::wstring Normalized(std::wstring value) {
	for (auto &ch : value) {
		if (ch == L'/') {
			ch = L'\\';
		} else if (ch >= L'A' && ch <= L'Z') {
			ch = wchar_t(ch - L'A' + L'a');
		}
	}
	return value;
}

[[nodiscard]] bool CommandUsesExecutable(
		const std::wstring &command,
		const std::wstring &executable) {
	const auto needle = Normalized(executable);
	return !needle.empty()
		&& (Normalized(command).find(needle) != std::wstring::npos);
}

[[nodiscard]] SavedValue ReadValue(
		const std::wstring &key,
		const wchar_t *name) {
	auto result = SavedValue();
	DWORD size = 0;
	const auto probed = RegGetValueW(
		HKEY_CURRENT_USER,
		key.c_str(),
		name,
		RRF_RT_REG_SZ,
		nullptr,
		nullptr,
		&size);
	if (probed != ERROR_SUCCESS || size < sizeof(wchar_t)) {
		return result;
	}
	auto buffer = std::wstring(size / sizeof(wchar_t), L'\0');
	const auto read = RegGetValueW(
		HKEY_CURRENT_USER,
		key.c_str(),
		name,
		RRF_RT_REG_SZ,
		nullptr,
		buffer.data(),
		&size);
	if (read != ERROR_SUCCESS) {
		return result;
	}
	result.present = true;
	result.text = buffer.c_str();
	return result;
}

void WriteValue(
		const std::wstring &key,
		const wchar_t *name,
		const SavedValue &saved) {
	HKEY opened = nullptr;
	const auto status = RegCreateKeyExW(
		HKEY_CURRENT_USER,
		key.c_str(),
		0,
		nullptr,
		REG_OPTION_NON_VOLATILE,
		KEY_SET_VALUE,
		nullptr,
		&opened,
		nullptr);
	if (status != ERROR_SUCCESS) {
		return;
	}
	if (saved.present) {
		const auto bytes = DWORD((saved.text.size() + 1) * sizeof(wchar_t));
		RegSetValueExW(
			opened,
			name,
			0,
			REG_SZ,
			reinterpret_cast<const BYTE *>(saved.text.c_str()),
			bytes);
	} else if (name) {
		RegDeleteValueW(opened, name);
	} else {
		RegDeleteValueW(opened, L"");
	}
	RegCloseKey(opened);
}

[[nodiscard]] SavedProtocol ReadLegacyProtocol(const wchar_t *protocol) {
	const auto base = std::wstring(L"Software\\Classes\\") + protocol;
	auto saved = SavedProtocol();
	saved.description = ReadValue(base, nullptr);
	saved.urlProtocol = ReadValue(base, L"URL Protocol");
	saved.icon = ReadValue(base + L"\\DefaultIcon", nullptr);
	saved.command = ReadValue(base + L"\\shell\\open\\command", nullptr);
	return saved;
}

void RestoreLegacyProtocol(
		const wchar_t *protocol,
		const SavedProtocol &saved) {
	const auto base = std::wstring(L"Software\\Classes\\") + protocol;
	WriteValue(base, nullptr, saved.description);
	WriteValue(base, L"URL Protocol", saved.urlProtocol);
	WriteValue(base + L"\\DefaultIcon", nullptr, saved.icon);
	WriteValue(base + L"\\shell\\open\\command", nullptr, saved.command);
}

[[nodiscard]] QString FromView(std::wstring_view text) {
	return QString::fromWCharArray(text.data(), int(text.size()));
}

#endif // FISHGRAM_BETA_IDENTITY

} // namespace

bool WriteShellLinkFile(
		const std::wstring &shortcutPath,
		const std::wstring &executablePath,
		const std::wstring &arguments,
		const std::wstring &workingDirectory,
		const std::wstring &appUserModelId,
		const CLSID &toastActivator) {
	IShellLinkW *link = nullptr;
	const auto createResult = CoCreateInstance(
		kShellLinkClsid,
		nullptr,
		CLSCTX_INPROC_SERVER,
		IID_PPV_ARGS(&link));
	if (!SUCCEEDED(createResult) || !link) {
		return false;
	}
	auto shellLink = Held();
	shellLink.value = link;

	auto hr = link->SetPath(executablePath.c_str());
	if (!SUCCEEDED(hr)) {
		return false;
	}
	hr = link->SetArguments(arguments.c_str());
	if (!SUCCEEDED(hr)) {
		return false;
	}
	hr = link->SetWorkingDirectory(workingDirectory.c_str());
	if (!SUCCEEDED(hr)) {
		return false;
	}

	IPropertyStore *store = nullptr;
	hr = link->QueryInterface(IID_PPV_ARGS(&store));
	if (!SUCCEEDED(hr) || !store) {
		return false;
	}
	auto propertyStore = Held();
	propertyStore.value = store;

	auto appIdPropVar = PROPVARIANT{};
	hr = InitPropVariantFromString(appUserModelId.c_str(), &appIdPropVar);
	if (!SUCCEEDED(hr)) {
		return false;
	}
	hr = store->SetValue(kAppUserModelId, appIdPropVar);
	PropVariantClear(&appIdPropVar);
	if (!SUCCEEDED(hr)) {
		return false;
	}

	auto startPinPropVar = PROPVARIANT{};
	hr = InitPropVariantFromUInt32(
		APPUSERMODEL_STARTPINOPTION_NOPINONINSTALL,
		&startPinPropVar);
	if (!SUCCEEDED(hr)) {
		return false;
	}
	hr = store->SetValue(kAppUserModelStartPinOption, startPinPropVar);
	PropVariantClear(&startPinPropVar);
	if (!SUCCEEDED(hr)) {
		return false;
	}

	auto toastActivatorPropVar = PROPVARIANT{};
	hr = InitPropVariantFromCLSID(toastActivator, &toastActivatorPropVar);
	if (!SUCCEEDED(hr)) {
		return false;
	}
	hr = store->SetValue(kAppUserModelToastActivator, toastActivatorPropVar);
	PropVariantClear(&toastActivatorPropVar);
	if (!SUCCEEDED(hr)) {
		return false;
	}

	hr = store->Commit();
	if (!SUCCEEDED(hr)) {
		return false;
	}

	IPersistFile *file = nullptr;
	hr = link->QueryInterface(IID_PPV_ARGS(&file));
	if (!SUCCEEDED(hr) || !file) {
		return false;
	}
	auto persistFile = Held();
	persistFile.value = file;
	hr = file->Save(shortcutPath.c_str(), TRUE);
	return SUCCEEDED(hr);
}

#ifdef FISHGRAM_BETA_IDENTITY

void RegisterBetaUrlSchemes(
		const QString &executable,
		const QString &arguments) {
	const auto schemes = {
		std::pair{ L"tg", L"Telegram Link" },
		std::pair{ L"tonsite", L"TonSite Link" },
		std::pair{ L"ton", L"Ton Link" },
	};
	struct Snapshot {
		const wchar_t *protocol;
		SavedProtocol values;
	};
	auto snapshots = std::vector<Snapshot>();
	snapshots.reserve(3);
	for (const auto &scheme : schemes) {
		snapshots.push_back({
			scheme.first,
			ReadLegacyProtocol(scheme.first),
		});
	}

	const auto nativeExe = QDir::toNativeSeparators(executable).toStdWString();
	const auto reg = [&](const wchar_t *protocol, const wchar_t *name) {
		base::Platform::RegisterUrlScheme(base::Platform::UrlSchemeDescriptor{
			.executable = executable,
			.arguments = arguments,
			.protocol = FromView(protocol),
			.protocolName = FromView(name),
			.shortAppName = FromView(
				WindowsAppIdentity::kBetaUrlShortAppName),
			.longAppName = FromView(WindowsAppIdentity::kBetaUrlLongAppName),
			.displayAppName = FromView(
				WindowsAppIdentity::kBetaUrlDisplayAppName),
			.displayAppDescription = FromView(
				WindowsAppIdentity::kBetaUrlDisplayAppName),
		});
	};
	for (const auto &scheme : schemes) {
		reg(scheme.first, scheme.second);
	}

	// Leave a protocol command that already points at another install alone.
	for (const auto &snapshot : snapshots) {
		if (!snapshot.values.command.present
			|| CommandUsesExecutable(
				snapshot.values.command.text,
				nativeExe)) {
			continue;
		}
		RestoreLegacyProtocol(snapshot.protocol, snapshot.values);
	}
}

#endif // FISHGRAM_BETA_IDENTITY

} // namespace Platform
