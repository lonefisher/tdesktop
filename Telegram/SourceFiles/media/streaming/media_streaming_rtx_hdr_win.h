/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <chrono>
#include <future>
#include <string>

struct ID3D12Resource;

namespace Media::Streaming {

// Driver NGX, D3D11 ABI. No application-local DLLs or driver profile writes.
// Feature 14 and its parameters follow Veyra-NRVideo v2.2.5 TrueHdrBackend.
// Keep the MSVC overload order of NVSDK_NGX_Parameter (NGX API 1.5).
class RtxTrueHdr final {
public:
	RtxTrueHdr() = default;
	RtxTrueHdr(const RtxTrueHdr &) = delete;
	RtxTrueHdr &operator=(const RtxTrueHdr &) = delete;

	~RtxTrueHdr() {
		reset();
	}

	enum class Status { Pending, Ready, Unavailable };

	[[nodiscard]] Status prepare(ID3D11Device *device, std::wstring cache) {
		if (!_started) {
			_started = true;
			if (!device || cache.empty()) {
				return Status::Unavailable;
			}
			_device = device;
			// Driver startup can take seconds. Never wait for it during paint.
			_init = std::async(std::launch::async, [this, cache = std::move(cache)] {
				return initialize(cache.c_str());
			});
		}
		if (_init.valid()) {
			if (_init.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
				return Status::Pending;
			}
			_available = _init.get();
		}
		return _available ? Status::Ready : Status::Unavailable;
	}

	[[nodiscard]] bool evaluate(
			ID3D11DeviceContext *context,
			ID3D11Texture2D *input,
			ID3D11Texture2D *output,
			unsigned peakNits) {
		if (!_available || !input || !output || !context) {
			return false;
		}
		D3D11_TEXTURE2D_DESC src = {}, dst = {};
		input->GetDesc(&src);
		output->GetDesc(&dst);
		if (src.Format != DXGI_FORMAT_R8G8B8A8_UNORM
			|| dst.Format != DXGI_FORMAT_R16G16B16A16_FLOAT
			|| src.Width != dst.Width
			|| src.Height != dst.Height
			|| !(src.BindFlags & D3D11_BIND_SHADER_RESOURCE)
			|| !(dst.BindFlags & D3D11_BIND_UNORDERED_ACCESS)) {
			return false;
		}
		if (!_handle && (_create(context, 14, _params, &_handle) != 1 || !_handle)) {
			return false;
		}
		_params->Set("Input1", static_cast<ID3D11Resource*>(input));
		_params->Set("Output", static_cast<ID3D11Resource*>(output));
		_params->Set("TrueHDR.InLeft", 0u);
		_params->Set("TrueHDR.InTop", 0u);
		_params->Set("TrueHDR.InRight", src.Width);
		_params->Set("TrueHDR.InBottom", src.Height);
		_params->Set("TrueHDR.OutLeft", 0u);
		_params->Set("TrueHDR.OutTop", 0u);
		_params->Set("TrueHDR.OutRight", dst.Width);
		_params->Set("TrueHDR.OutBottom", dst.Height);
		_params->Set("TrueHDR.Contrast", 125u);
		_params->Set("TrueHDR.Saturation", 75u);
		_params->Set("TrueHDR.MiddleGray", 44u);
		_params->Set("TrueHDR.MaxLuminance", peakNits);
		return _evaluate(context, _handle, _params, nullptr) == 1;
	}

	void reset() {
		if (_init.valid()) {
			_init.wait();
			_init = {};
		}
		if (_handle) {
			_release(_handle);
			_handle = nullptr;
		}
		if (_params) {
			_destroy(_params);
			_params = nullptr;
		}
		if (_initialized) {
			// ReleaseFeature can enqueue work on our dedicated D3D11 context.
			// Flush AFTER releasing the feature, before tearing down the core.
			Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
			_device->GetImmediateContext(&context);
			context->ClearState();
			context->Flush();
			_shutdown(_device.Get());
			_initialized = false;
		}
		if (_module) {
			FreeLibrary(_module);
			_module = nullptr;
		}
		_device.Reset();
		_started = _available = false;
	}

private:
	using Result = unsigned;
	struct Params {
		virtual void Set(const char*, unsigned long long) = 0;
		virtual void Set(const char*, float) = 0;
		virtual void Set(const char*, double) = 0;
		virtual void Set(const char*, unsigned) = 0;
		virtual void Set(const char*, int) = 0;
		virtual void Set(const char*, ID3D11Resource*) = 0;
		virtual void Set(const char*, ID3D12Resource*) = 0;
		virtual void Set(const char*, void*) = 0;
		virtual Result Get(const char*, unsigned long long*) const = 0;
		virtual Result Get(const char*, float*) const = 0;
		virtual Result Get(const char*, double*) const = 0;
		virtual Result Get(const char*, unsigned*) const = 0;
		virtual Result Get(const char*, int*) const = 0;
		virtual Result Get(const char*, ID3D11Resource**) const = 0;
		virtual Result Get(const char*, ID3D12Resource**) const = 0;
		virtual Result Get(const char*, void**) const = 0;
		virtual void Reset() = 0;
	};
	template <typename T>
	bool bind(T &function, const char *name) {
		function = reinterpret_cast<T>(GetProcAddress(_module, name));
		return function != nullptr;
	}

	bool initialize(const wchar_t *cache) {
		wchar_t path[MAX_PATH] = {};
		DWORD bytes = sizeof(path);
		if (RegGetValueW(
				HKEY_LOCAL_MACHINE,
				L"SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore",
				L"FullPath",
				RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
				nullptr,
				path,
				&bytes) != ERROR_SUCCESS) {
			return false;
		}
		wchar_t system[MAX_PATH] = {};
		const auto length = GetSystemDirectoryW(system, MAX_PATH);
		if (!length || length >= MAX_PATH) {
			return false;
		}
		const auto prefix = std::wstring(system) + L"\\DriverStore\\FileRepository\\";
		if (_wcsnicmp(path, prefix.c_str(), prefix.size())
			|| _wcsnicmp(path + prefix.size(), L"nv", 2)
			|| wcspbrk(path + prefix.size(), L"\\/:")) {
			return false;
		}
		const auto dll = std::wstring(path) + L"\\_nvngx.dll";
		_module = LoadLibraryExW(dll.c_str(), nullptr,
			LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
		Result (*init)(unsigned long long, const wchar_t*, ID3D11Device*, unsigned, const void*) = nullptr;
		Result (*caps)(Params**) = nullptr;
		Result (*allocate)(Params**) = nullptr;
		if (!_module
			|| !bind(init, "NVSDK_NGX_D3D11_Init_Ext")
			|| !bind(caps, "NVSDK_NGX_D3D11_GetCapabilityParameters")
			|| !bind(allocate, "NVSDK_NGX_D3D11_AllocateParameters")
			|| !bind(_destroy, "NVSDK_NGX_D3D11_DestroyParameters")
			|| !bind(_create, "NVSDK_NGX_D3D11_CreateFeature")
			|| !bind(_evaluate, "NVSDK_NGX_D3D11_EvaluateFeature")
			|| !bind(_release, "NVSDK_NGX_D3D11_ReleaseFeature")
			|| !bind(_shutdown, "NVSDK_NGX_D3D11_Shutdown1")
			|| init(0, cache, _device.Get(), 0x15, nullptr) != 1) {
			return false;
		}
		_initialized = true;
		Params *features = nullptr;
		if (caps(&features) != 1 || !features) {
			return false;
		}
		auto available = 0;
		const auto ok = features->Get("TrueHDR.Available", &available) == 1;
		_destroy(features);
		return ok && available == 1 && allocate(&_params) == 1 && _params;
	}

	Microsoft::WRL::ComPtr<ID3D11Device> _device;
	HMODULE _module = nullptr;
	Params *_params = nullptr;
	void *_handle = nullptr;
	Result (*_destroy)(Params*) = nullptr;
	Result (*_create)(ID3D11DeviceContext*, unsigned, Params*, void**) = nullptr;
	Result (*_evaluate)(ID3D11DeviceContext*, const void*, const Params*, void*) = nullptr;
	Result (*_release)(void*) = nullptr;
	Result (*_shutdown)(ID3D11Device*) = nullptr;
	std::future<bool> _init;
	bool _started = false;
	bool _initialized = false;
	bool _available = false;
};

} // namespace Media::Streaming
