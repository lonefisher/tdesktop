/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "platform/win/windows_shell_identity.h"
#include "platform/win/windows_app_user_model_identity.h"
#include "base/platform/base_platform_url_scheme.h"

#include <windows.h>
#include <shlguid.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propvarutil.h>

#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

constexpr auto kOfficialAumid = L"FishGram.Desktop";
constexpr auto kOfficialLnk = L"FishGram.lnk";
constexpr auto kToast = L"{B6CB0D96-E271-4D11-8356-447586ED944B}";

struct Layout {
	std::wstring root;
	std::wstring officialExe;
	std::wstring betaExe;
	std::wstring officialLnk;
	std::wstring betaLnk;
};

int gFailures = 0;

void Print(const std::wstring &text) {
	auto narrow = std::string();
	narrow.reserve(text.size());
	for (const auto ch : text) {
		narrow.push_back((ch >= 32 && ch < 127) ? char(ch) : '?');
	}
	std::cout << narrow << '\n';
}

void Fail(const std::wstring &text) {
	Print(L"FAIL " + text);
	++gFailures;
}

[[nodiscard]] std::wstring ReadSz(
		const wchar_t *key,
		const wchar_t *name) {
	DWORD size = 0;
	if (RegGetValueW(
			HKEY_CURRENT_USER,
			key,
			name,
			RRF_RT_REG_SZ,
			nullptr,
			nullptr,
			&size) != ERROR_SUCCESS
		|| size < sizeof(wchar_t)) {
		return L"<missing>";
	}
	auto buffer = std::wstring(size / sizeof(wchar_t), L'\0');
	if (RegGetValueW(
			HKEY_CURRENT_USER,
			key,
			name,
			RRF_RT_REG_SZ,
			nullptr,
			buffer.data(),
			&size) != ERROR_SUCCESS) {
		return L"<missing>";
	}
	return buffer.c_str();
}

void DumpValue(const wchar_t *key, const wchar_t *name) {
	const auto label = std::wstring(key)
		+ (name ? (std::wstring(L" / ") + name) : L" / (default)");
	Print(label + L" = " + ReadSz(key, name));
}

void DumpRegistry(const wchar_t *title) {
	Print(std::wstring(L"==== ") + title + L" ====");
	const auto protocols = { L"tg", L"tonsite", L"ton" };
	for (const auto protocol : protocols) {
		const auto base = std::wstring(L"Software\\Classes\\") + protocol;
		DumpValue(base.c_str(), nullptr);
		DumpValue((base + L"\\shell\\open\\command").c_str(), nullptr);
		const auto official = std::wstring(L"Software\\Classes\\tdesktop.")
			+ protocol;
		const auto beta = std::wstring(L"Software\\Classes\\fishgrambeta.")
			+ protocol;
		DumpValue((official + L"\\shell\\open\\command").c_str(), nullptr);
		DumpValue((beta + L"\\shell\\open\\command").c_str(), nullptr);
		DumpValue(
			L"Software\\FishGram\\Capabilities\\UrlAssociations",
			protocol);
		DumpValue(
			L"Software\\FishGramBeta\\Capabilities\\UrlAssociations",
			protocol);
	}
	DumpValue(L"Software\\FishGram\\Capabilities", L"ApplicationName");
	DumpValue(L"Software\\FishGramBeta\\Capabilities", L"ApplicationName");
	DumpValue(L"Software\\RegisteredApplications", L"FishGram");
	DumpValue(L"Software\\RegisteredApplications", L"FishGram BETA");
}

void DeleteTree(const wchar_t *key) {
	RegDeleteTreeW(HKEY_CURRENT_USER, key);
}

[[nodiscard]] Layout MakeLayout(const std::wstring &root) {
	auto layout = Layout();
	layout.root = root;
	layout.officialExe = root + L"\\official\\Telegram.exe";
	layout.betaExe = root + L"\\beta\\Telegram.exe";
	layout.officialLnk = root + L"\\Start Menu\\" + kOfficialLnk;
	layout.betaLnk = root
		+ L"\\Start Menu\\"
		+ Platform::WindowsAppIdentity::ShortcutFileName();
	return layout;
}

void WriteDummyExe(const std::wstring &path) {
	std::filesystem::create_directories(
		std::filesystem::path(path).parent_path());
	auto file = CreateFileW(
		path.c_str(),
		GENERIC_WRITE,
		0,
		nullptr,
		CREATE_ALWAYS,
		FILE_ATTRIBUTE_NORMAL,
		nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		Fail(L"could not create " + path);
		return;
	}
	const char bytes[] = "MZ";
	DWORD written = 0;
	WriteFile(file, bytes, 2, &written, nullptr);
	CloseHandle(file);
}

[[nodiscard]] CLSID ToastId() {
	auto id = CLSID();
	if (CLSIDFromString(kToast, &id) != S_OK) {
		Fail(L"toast CLSID");
	}
	return id;
}

void RegisterOfficial(const Layout &layout) {
	const auto executable = QString::fromWCharArray(
		layout.officialExe.c_str());
	const auto arguments = QString::fromWCharArray(
		L"-workdir \"C:\\FishGramData\"");
	const auto reg = [&](const wchar_t *protocol, const wchar_t *name) {
		base::Platform::RegisterUrlScheme({
			.executable = executable,
			.arguments = arguments,
			.protocol = QString::fromWCharArray(protocol),
			.protocolName = QString::fromWCharArray(name),
			.shortAppName = QString::fromWCharArray(L"tdesktop"),
			.longAppName = QString::fromWCharArray(L"FishGram"),
			.displayAppName = QString::fromWCharArray(L"FishGram"),
			.displayAppDescription = QString::fromWCharArray(L"FishGram"),
		});
	};
	reg(L"tg", L"Telegram Link");
	reg(L"tonsite", L"TonSite Link");
	reg(L"ton", L"Ton Link");
	if (!Platform::WriteShellLinkFile(
			layout.officialLnk,
			layout.officialExe,
			L"",
			L"C:\\FishGramData",
			kOfficialAumid,
			ToastId())) {
		Fail(L"official shortcut was not written");
	}
}

void RegisterBeta(const Layout &layout) {
	Platform::RegisterBetaUrlSchemes(
		QString::fromWCharArray(layout.betaExe.c_str()),
		QString::fromWCharArray(L"-workdir \"C:\\FishGramBetaData\""));
	if (!Platform::WriteShellLinkFile(
			layout.betaLnk,
			layout.betaExe,
			L"",
			L"C:\\FishGramBetaData",
			Platform::WindowsAppIdentity::AppUserModelIdBase(),
			ToastId())) {
		Fail(L"beta shortcut was not written");
	}
}

[[nodiscard]] std::wstring Lower(std::wstring value) {
	for (auto &ch : value) {
		if (ch >= L'A' && ch <= L'Z') {
			ch = wchar_t(ch - L'A' + L'a');
		}
	}
	return value;
}

[[nodiscard]] bool Contains(
		const std::wstring &haystack,
		const std::wstring &needle) {
	return Lower(haystack).find(Lower(needle)) != std::wstring::npos;
}

void RequireContains(
		const wchar_t *key,
		const wchar_t *name,
		const std::wstring &needle) {
	const auto value = ReadSz(key, name);
	if (!Contains(value, needle)) {
		Fail(std::wstring(key) + L" missing " + needle + L" in " + value);
	}
}

void RequireEquals(
		const wchar_t *key,
		const wchar_t *name,
		const std::wstring &expected) {
	const auto value = ReadSz(key, name);
	if (value != expected) {
		Fail(std::wstring(key)
			+ (name ? (std::wstring(L" / ") + name) : L"")
			+ L" expected "
			+ expected
			+ L" got "
			+ value);
	}
}

void RequireAbsent(const std::wstring &haystack, const std::wstring &needle) {
	if (Contains(haystack, needle)) {
		Fail(L"value still contains " + needle + L" : " + haystack);
	}
}

[[nodiscard]] std::wstring ReadLinkId(const std::wstring &path) {
	IShellLinkW *link = nullptr;
	if (CoCreateInstance(
			CLSID_ShellLink,
			nullptr,
			CLSCTX_INPROC_SERVER,
			IID_PPV_ARGS(&link)) != S_OK) {
		return L"<no link>";
	}
	IPersistFile *file = nullptr;
	IPropertyStore *store = nullptr;
	auto result = std::wstring(L"<no id>");
	if (link->QueryInterface(IID_PPV_ARGS(&file)) == S_OK
		&& file->Load(path.c_str(), STGM_READ) == S_OK
		&& link->QueryInterface(IID_PPV_ARGS(&store)) == S_OK) {
		auto value = PROPVARIANT{};
		const PROPERTYKEY key = {
			{
				0x9F4C2855,
				0x9F79,
				0x4B39,
				{ 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 },
			},
			5,
		};
		if (store->GetValue(key, &value) == S_OK) {
			wchar_t text[256] = {};
			if (SUCCEEDED(PropVariantToString(value, text, 256))) {
				result = text;
			}
			PropVariantClear(&value);
		}
	}
	if (store) {
		store->Release();
	}
	if (file) {
		file->Release();
	}
	link->Release();
	return result;
}

void Check(const Layout &layout) {
	using namespace Platform::WindowsAppIdentity;
	if (AppUserModelIdBase() == kOfficialAumid
		|| ShortcutFileName() == kOfficialLnk
		|| kBetaUrlShortAppName != L"fishgrambeta"
		|| kBetaUrlLongAppName != L"FishGramBeta"
		|| kBetaUrlDisplayAppName != L"FishGram BETA") {
		Fail(L"beta identity constants are not distinct");
	}
	Print(L"beta AppUserModelID base " + AppUserModelIdBase());
	Print(L"beta shortcut " + ShortcutFileName());
	Print(L"official lnk id " + ReadLinkId(layout.officialLnk));
	Print(L"beta lnk id " + ReadLinkId(layout.betaLnk));

	const auto protocols = { L"tg", L"tonsite", L"ton" };
	for (const auto protocol : protocols) {
		const auto legacy = std::wstring(L"Software\\Classes\\")
			+ protocol
			+ L"\\shell\\open\\command";
		const auto official = std::wstring(L"Software\\Classes\\tdesktop.")
			+ protocol
			+ L"\\shell\\open\\command";
		const auto beta = std::wstring(L"Software\\Classes\\fishgrambeta.")
			+ protocol
			+ L"\\shell\\open\\command";
		RequireContains(
			legacy.c_str(),
			nullptr,
			layout.officialExe);
		RequireAbsent(ReadSz(legacy.c_str(), nullptr), layout.betaExe);
		RequireContains(
			official.c_str(),
			nullptr,
			layout.officialExe);
		RequireContains(beta.c_str(), nullptr, layout.betaExe);
		RequireEquals(
			L"Software\\FishGram\\Capabilities\\UrlAssociations",
			protocol,
			std::wstring(L"tdesktop.") + protocol);
		RequireEquals(
			L"Software\\FishGramBeta\\Capabilities\\UrlAssociations",
			protocol,
			std::wstring(L"fishgrambeta.") + protocol);
	}
	RequireEquals(
		L"Software\\FishGram\\Capabilities",
		L"ApplicationName",
		L"FishGram");
	RequireEquals(
		L"Software\\FishGramBeta\\Capabilities",
		L"ApplicationName",
		L"FishGram BETA");
	RequireEquals(
		L"Software\\RegisteredApplications",
		L"FishGram",
		L"SOFTWARE\\FishGram\\Capabilities");
	RequireEquals(
		L"Software\\RegisteredApplications",
		L"FishGram BETA",
		L"SOFTWARE\\FishGramBeta\\Capabilities");
	if (ReadLinkId(layout.officialLnk) != kOfficialAumid) {
		Fail(L"official shortcut AppUserModelID");
	}
	if (ReadLinkId(layout.betaLnk)
		!= Platform::WindowsAppIdentity::AppUserModelIdBase()) {
		Fail(L"beta shortcut AppUserModelID");
	}
	if (layout.officialLnk == layout.betaLnk) {
		Fail(L"shortcut paths are the same");
	}
	if (!std::filesystem::exists(layout.officialLnk)
		|| !std::filesystem::exists(layout.betaLnk)) {
		Fail(L"one shortcut file is missing");
	}
}

void Prepare(const Layout &layout) {
	const wchar_t *keys[] = {
		L"Software\\Classes\\tg",
		L"Software\\Classes\\tonsite",
		L"Software\\Classes\\ton",
		L"Software\\Classes\\tdesktop.tg",
		L"Software\\Classes\\tdesktop.tonsite",
		L"Software\\Classes\\tdesktop.ton",
		L"Software\\Classes\\fishgrambeta.tg",
		L"Software\\Classes\\fishgrambeta.tonsite",
		L"Software\\Classes\\fishgrambeta.ton",
		L"Software\\FishGram",
		L"Software\\FishGramBeta",
	};
	for (const auto key : keys) {
		DeleteTree(key);
	}
	RegDeleteKeyValueW(
		HKEY_CURRENT_USER,
		L"Software\\RegisteredApplications",
		L"FishGram");
	RegDeleteKeyValueW(
		HKEY_CURRENT_USER,
		L"Software\\RegisteredApplications",
		L"FishGram BETA");
	std::filesystem::create_directories(
		std::filesystem::path(layout.root) / L"Start Menu");
	WriteDummyExe(layout.officialExe);
	WriteDummyExe(layout.betaExe);
	DumpRegistry(L"before");
}

} // namespace

int main(int argc, char **argv) {
	if (argc != 3) {
		Print(L"usage: proof.exe <directory> prepare|official|beta|check");
		return 2;
	}
	const auto root = std::wstring(argv[1], argv[1] + std::strlen(argv[1]));
	const auto step = std::wstring(argv[2], argv[2] + std::strlen(argv[2]));
	const auto layout = MakeLayout(root);
	auto com = false;
	if (step != L"prepare") {
		com = SUCCEEDED(CoInitializeEx(
			nullptr,
			COINIT_APARTMENTTHREADED));
	}
	if (step == L"prepare") {
		Prepare(layout);
	} else if (step == L"official") {
		RegisterOfficial(layout);
		DumpRegistry(L"after official");
		Print(L"official lnk id " + ReadLinkId(layout.officialLnk));
	} else if (step == L"beta") {
		RegisterBeta(layout);
		DumpRegistry(L"after beta");
		Print(L"official lnk id " + ReadLinkId(layout.officialLnk));
		Print(L"beta lnk id " + ReadLinkId(layout.betaLnk));
	} else if (step == L"check") {
		DumpRegistry(L"check");
		Check(layout);
	} else {
		Print(L"unknown step");
		gFailures = 1;
	}
	if (com) {
		CoUninitialize();
	}
	if (gFailures) {
		Print(L"failures " + std::to_wstring(gFailures));
		return 1;
	}
	Print(L"ok " + step);
	return 0;
}
