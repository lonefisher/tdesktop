/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "media/streaming/media_streaming_rtx_vsr_plan.h"
#include "media/streaming/media_streaming_video_color.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

int Failed = 0;

void Check(bool ok, const char *name) {
	if (ok) {
		return;
	}
	std::fprintf(stderr, "FAIL %s\n", name);
	++Failed;
}

using namespace Media::Streaming;

void TestVideoColor() {
	const auto unknown = VideoMatrix::Unspecified;
	Check(ResolveVideoColor(unknown, false, 719).matrix == VideoMatrix::Bt601,
		"unmarked SD uses BT.601");
	Check(ResolveVideoColor(unknown, false, 720).matrix == VideoMatrix::Bt709,
		"unmarked HD uses BT.709");
	const auto sd = ResolveVideoColor(VideoMatrix::Bt709, true, 480);
	Check(sd.matrix == VideoMatrix::Bt709 && sd.fullRange,
		"explicit full-range BT.709 overrides SD default");
	const auto hd = ResolveVideoColor(VideoMatrix::Bt601, false, 1080);
	Check(hd.matrix == VideoMatrix::Bt601 && !hd.fullRange,
		"explicit limited BT.601 overrides HD default");
	const auto wide = ResolveVideoColor(VideoMatrix::Bt2020, true, 2160);
	Check(wide.matrix == VideoMatrix::Bt2020 && wide.fullRange,
		"explicit BT.2020 keeps full range");
}

void TestIndependentViewerScale() {
	const auto source = RtxVsrSize{ 1920, 1080 };
	const auto target = RtxViewerTarget(source);
	const auto outputs = RtxVsrOutputs(source, target);
	Check(outputs.count && outputs.sizes[0] == RtxVsrSize{ 3840, 2160 },
		"1080p viewer always requests 4K");
	const auto viewport = RtxVsrSize{ 3840, 2160 };
	Check(ViewerDisplaySize(source, viewport, 1., -1.)
		== RtxVsrSize{ 2560, 1440 }, "4K intermediate to QHD");
	Check(ViewerDisplaySize(source, viewport, 1., 2. / 3.)
		== RtxVsrSize{ 1280, 720 }, "4K intermediate to 720p");
	Check(ViewerDisplaySize(source, { 1920, 1080 }, 2., -1.)
		== RtxVsrSize{ 1280, 720 }, "QHD at 200 percent");
	Check(ViewerDisplaySize(source, viewport, 1.5, 1.)
		== RtxVsrSize{ 1280, 720 }, "original at 150 percent");
	Check(ViewerDisplaySize(source, { 1100, 450 }, 1., -1.)
		== RtxVsrSize{ 800, 450 }, "fit small viewport");
	Check(ViewerDisplaySize(source, viewport, 1., 0.)
		== viewport, "fullscreen fit");
	Check(ViewerDisplaySize({ 1080, 1920 }, viewport, 1., -1.)
		== RtxVsrSize{ 810, 1440 }, "portrait QHD");
	Check(RtxViewerTarget({ 1280, 720 }) == RtxVsrSize{ 2560, 1440 },
		"720p intermediate stays 2x even in fullscreen");
	Check(!RtxVsrOutputs(viewport, RtxViewerTarget(viewport)).count,
		"4K source exceeds available upscale range");
}

void TestDeviceProbeCache() {
	auto vsr = RtxSupport::Unknown;
	auto hdr = RtxSupport::Unknown;
	auto probes = 0;
	auto drops = 0;
	const auto paint = [&](bool deviceAvailable) {
		ProbeRtxDeviceOnce(vsr, hdr, [&] {
			++probes;
			if (!deviceAvailable) {
				return false;
			}
			vsr = RtxSupport::No;
			return true;
		}, [&] {
			++drops;
			vsr = hdr = RtxSupport::Unknown;
		});
	};
	for (auto i = 0; i != 100; ++i) {
		paint(false);
	}
	Check(probes == 1 && drops == 1, "failed HDR-first probe runs once");
	Check(vsr == RtxSupport::No && hdr == RtxSupport::No,
		"device failure survives resource cleanup");

	vsr = hdr = RtxSupport::Unknown;
	paint(true);
	paint(true);
	Check(probes == 2 && drops == 1, "reset allows a fresh device probe");
	Check(vsr == RtxSupport::No && hdr == RtxSupport::Unknown,
		"VSR rejection leaves NGX initialization possible");
}

void TestSharedToggle() {
	const auto missing = RtxBoolPrefEnabled(false, false);
	const auto storedOn = RtxBoolPrefEnabled(true, true);
	const auto storedOff = RtxBoolPrefEnabled(true, false);
	const auto onRow = RtxVsrToggleState(storedOn, true);
	const auto offRow = RtxVsrToggleState(storedOff, true);
	const auto gray = RtxVsrToggleState(storedOn, false);
	const auto defaultRow = RtxVsrToggleState(missing, true);

	Check(missing, "missing pref is the settings default");
	Check(onRow.checked && onRow.available, "settings on is a checked row");
	Check(!offRow.checked && offRow.available, "settings off is unchecked");
	Check(defaultRow.checked, "viewer row follows the default");
	Check(gray.checked && !gray.available, "unsupported stays checked and gray");
	Check(!RtxVsrStoredAfterToggle(storedOn, true), "menu off matches settings off");
	Check(RtxVsrStoredAfterToggle(storedOff, true), "menu on matches settings on");
	Check(
		RtxVsrStoredAfterToggle(missing, true) == !missing,
		"default toggle writes the opposite");
	Check(
		RtxVsrStoredAfterToggle(storedOn, false) == storedOn,
		"gray row does not write");
	Check(
		RtxVsrStoredAfterToggle(storedOff, false) == storedOff,
		"gray off stays off");
}

void TestPrefAndAdapter() {
	Check(
		std::string(kRtxVideoSuperResolutionPref)
			== "fishgram/rtx_video_super_resolution",
		"pref key");
	Check(kRtxVideoSuperResolutionDefault, "default follows the driver");
	Check(RtxBoolPrefEnabled(false, false), "missing pref stays on");
	Check(!RtxBoolPrefEnabled(true, false), "stored off stays off");
	Check(RtxBoolPrefEnabled(true, true), "stored on stays on");

	Check(RtxAdapterQualifies(kRtxNvidiaVendorId, false, false), "nvidia");
	Check(!RtxAdapterQualifies(kRtxNvidiaVendorId, true, false), "software");
	Check(!RtxAdapterQualifies(kRtxNvidiaVendorId, false, true), "remote");
	Check(!RtxAdapterQualifies(0x8086u, false, false), "not nvidia");
	Check(RtxAdapterQualifies(0x10DEu, false, false), "any nvidia vendor");
}

void TestPlan() {
	const auto source = RtxVsrSize{ 640, 360 };
	const auto follow = PlanRtxVideoSuperResolution(
		RtxBoolPrefEnabled(false, false),
		true,
		false,
		source,
		{ 1280, 720 });
	Check(follow.decision == RtxVsrDecision::Upscale, "default requests vsr");

	const auto off = PlanRtxVideoSuperResolution(
		RtxBoolPrefEnabled(true, false),
		true,
		false,
		source,
		{ 1280, 720 });
	Check(off.decision == RtxVsrDecision::Skip, "explicit off skips");

	const auto unsupported = PlanRtxVideoSuperResolution(
		true,
		false,
		false,
		source,
		{ 1280, 720 });
	Check(unsupported.decision == RtxVsrDecision::Skip, "unsupported skips");

	const auto blocked = PlanRtxVideoSuperResolution(
		true,
		true,
		true,
		source,
		{ 1280, 720 });
	Check(blocked.decision == RtxVsrDecision::Skip, "blocked skips");

	const auto same = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		source,
		source);
	Check(same.decision == RtxVsrDecision::Skip, "no upscale skips");

	const auto oneSide = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		source,
		{ 1280, 360 });
	Check(oneSide.decision == RtxVsrDecision::Skip, "one side skips");

	const auto odd = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 641, 361 },
		{ 1280, 720 });
	Check(odd.decision == RtxVsrDecision::Upscale, "odd source is cropped");
	Check(odd.output == RtxVsrSize{ 1280, 720 }, "odd crop is 2x");

	const auto tiny = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 32, 32 },
		{ 200, 200 });
	Check(tiny.decision == RtxVsrDecision::Skip, "tiny source skips");

	const auto doubled = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		source,
		{ 1280, 720 });
	Check(doubled.decision == RtxVsrDecision::Upscale, "2x upscales");
	Check(doubled.output == RtxVsrSize{ 1280, 720 }, "2x size");

	const auto capped = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 100, 100 },
		{ 10000, 10000 });
	Check(capped.output == RtxVsrSize{ 400, 400 }, "scale cap");

	const auto edge = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 1920, 1080 },
		{ 8000, 4500 });
	Check(edge.output == RtxVsrSize{ 3840, 2160 }, "long edge cap");

	const auto fullHd = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 3840, 2160 },
		{ 7680, 4320 });
	Check(fullHd.decision == RtxVsrDecision::Skip, "4k source stays");

	const auto outputs = RtxVsrOutputs({ 1920, 1080 }, { 8000, 4500 });
	Check(outputs.count == 2, "fallback count");
	Check(outputs.sizes[0] == RtxVsrSize{ 3840, 2160 }, "primary 4k");
	Check(outputs.sizes[1] == RtxVsrSize{ 2560, 1440 }, "fallback 1440p");
}

void Test720pAndRejectReasons() {
	const auto hd = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 1280, 720 },
		{ 3840, 2160 });
	Check(hd.decision == RtxVsrDecision::Upscale, "720p to 4k upscales");
	Check(hd.output == RtxVsrSize{ 3840, 2160 }, "720p to 4k is 3x");
	Check(hd.output.width == 1280 * 3, "720p width scale is 3");
	Check(hd.output.height == 720 * 3, "720p height scale is 3");

	const auto fullHd = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 1920, 1080 },
		{ 3840, 2160 });
	Check(fullHd.decision == RtxVsrDecision::Upscale, "1080p to 4k upscales");
	Check(fullHd.output == RtxVsrSize{ 3840, 2160 }, "1080p to 4k is 2x");

	const auto oddHd = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 1281, 721 },
		{ 3840, 2160 });
	Check(oddHd.decision == RtxVsrDecision::Upscale, "odd 720p still upscales");
	Check(oddHd.output == RtxVsrSize{ 3840, 2160 }, "odd 720p crops to 3x");

	Check(
		RtxVsrRejectReasonFor({ 1280, 720 }, { 3840, 2160 })
			== RtxVsrRejectReason::None,
		"720p reason none");
	Check(
		RtxVsrRejectReasonFor({ 1280, 720 }, {})
			== RtxVsrRejectReason::EmptyTarget,
		"empty target");
	Check(
		std::string(RtxVsrRejectReasonName(RtxVsrRejectReason::EmptyTarget))
			== "empty-target",
		"empty target name");
	Check(
		RtxVsrRejectReasonFor({ 1280, 720 }, { 1280, 720 })
			== RtxVsrRejectReason::TargetNotLarger,
		"same size");
	Check(
		RtxVsrRejectReasonFor({ 1280, 720 }, { 1920, 720 })
			== RtxVsrRejectReason::OneSide,
		"one side");
	Check(
		RtxVsrRejectReasonFor({ 32, 720 }, { 3840, 2160 })
			== RtxVsrRejectReason::TinySource,
		"tiny edge");
	Check(
		RtxVsrRejectReasonFor({ 3840, 2160 }, { 7680, 4320 })
			== RtxVsrRejectReason::AlreadyLarge,
		"4k source stays large");
	Check(
		RtxEvenSize({ 1281, 721 }) == RtxVsrSize{ 1280, 720 },
		"even crop");
	const auto collapsed = RtxVsrRejectReasonFor({ 100, 100 }, { 101, 200 });
	Check(collapsed == RtxVsrRejectReason::EvenFit, "even fit collapses");
}

void TestFallbackList() {
	const auto outputs = RtxVsrOutputs({ 1920, 1080 }, { 8000, 4500 });
	Check(outputs.count >= 2, "has a smaller fallback");
	Check(outputs.sizes[1] == RtxVsrSize{ 2560, 1440 }, "1440 fallback");
	auto sawSame = false;
	for (auto i = 0; i != outputs.count; ++i) {
		if (outputs.sizes[i] == RtxVsrSize{ 1920, 1080 }) {
			sawSame = true;
		}
	}
	Check(!sawSame, "1920 fallback is not an upscale");
}

void TestSession() {
	auto session = RtxVsrSession();
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Failed);
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Failed);
	Check(session.state == RtxVsrSessionState::Ready, "two failures stay");
	Check(session.failures == 2, "failure count");
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Ok);
	Check(session.failures == 0, "success resets count");
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Failed);
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Failed);
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Failed);
	Check(session.state == RtxVsrSessionState::Blocked, "budget blocks");
	Check(RtxVsrBlocked(session), "blocked query");
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Ok);
	Check(session.state == RtxVsrSessionState::Blocked, "ok does not unblock");
	session = ResetRtxVsrSession();
	Check(session.state == RtxVsrSessionState::Ready, "reset opens");
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Unsupported);
	Check(
		session.state == RtxVsrSessionState::Unsupported,
		"driver unsupported");
	session = NoteRtxVsrResult(session, RtxVsrBackendResult::Failed);
	Check(
		session.state == RtxVsrSessionState::Unsupported,
		"unsupported sticks");
	session = ResetRtxVsrSession();
	Check(!RtxVsrBlocked(session), "reset clears block");
}

void TestPackAndBlank() {
	const unsigned char y[] = { 1, 2, 3, 4 };
	const unsigned char u[] = { 5 };
	const unsigned char v[] = { 6 };
	unsigned char dest[8] = {};
	Check(PackNv12(y, 2, u, 1, v, 1, 2, 2, dest, 2), "pack nv12");
	const unsigned char expected[] = { 1, 2, 3, 4, 5, 6 };
	Check(std::memcmp(dest, expected, 6) == 0, "nv12 bytes");
	Check(!PackNv12(y, 2, u, 1, v, 1, 3, 2, dest, 2), "odd pack rejected");

	unsigned char black[16] = {};
	unsigned char white[16];
	std::memset(white, 200, sizeof(white));
	Check(RtxSampleMaxByte(black, 2, 2, 8, 4, 3) == 0, "black sample");
	Check(RtxSampleMaxByte(white, 2, 2, 8, 4, 3) == 200, "white sample");
	Check(RtxOutputRejectedAsBlank(200, 0), "blank output rejected");
	Check(!RtxOutputRejectedAsBlank(0, 0), "black source kept");
	Check(!RtxOutputRejectedAsBlank(200, 1), "visible output kept");
}

void TestHdrCutouts() {
	struct Image {
		int width = 0;
		bool isNull() const { return !width; }
	};
	for (const auto shown : { false, true }) {
		for (const auto controls : { false, true, false }) {
			for (const auto vsr : { false, true }) {
				auto upscales = 0;
				const auto base = ComposeRtxHdr({ vsr, false, controls }, [&] {
					++upscales;
					return Image{ 3840 };
				}, [](Image) {
					Check(false, "NR disabled");
					return Image();
				}, [&](Image image, bool toneMapOnly) {
					Check(image.width == ((vsr && controls) ? 3840 : 0),
						"only cutouts need a separate VSR picture");
					Check(toneMapOnly == (!vsr || controls),
						"direct HDR handles VSR when controls hide");
					return shown;
				});
				const auto exposed = vsr && (controls || !shown);
				Check(base.width == (exposed ? 3840 : 0),
					"cutouts and failed HDR retain enhanced SDR");
				Check(upscales == int(exposed), "no redundant VSR readback");
			}
		}
	}
	const auto fallback = ComposeRtxHdr({ true, true, true }, [] {
		return Image{ 2560 };
	}, [](Image) {
		return Image();
	}, [](Image image, bool toneMapOnly) {
		Check(toneMapOnly && image.width == 2560, "HDR reuses VSR without NR");
		return true;
	});
	Check(fallback.width == 2560, "unavailable NR preserves VSR");
}

void TestHdrContinuity() {
	for (const auto driver : { false, true }) {
		Check(ChooseRtxHdrBackend(true, driver) == RtxHdrBackend::Ngx,
			"NGX availability does not follow the driver video preference");
	}
	Check(ChooseRtxHdrBackend(false, true) == RtxHdrBackend::Driver,
		"driver path is still usable without NGX");
	Check(ChooseRtxHdrBackend(false, false) == RtxHdrBackend::None,
		"no false HDR capability");
	auto held = false;
	auto renders = 0;
	for (auto i = 0; i != 100; ++i) {
		const auto action = RtxHdrOnInput(true, true, held);
		Check(action != RtxHdrInputAction::Release, "input never reveals SDR");
		held = action == RtxHdrInputAction::Hold;
		renders += (action == RtxHdrInputAction::Render);
	}
	Check(renders == 50, "continuous input cannot freeze video");
	Check(RtxHdrOnInput(true, false, false) == RtxHdrInputAction::Render,
		"redraw changed geometry or control cutouts");
	Check(RtxHdrOnInput(false, true, true) == RtxHdrInputAction::Release,
		"release on menu, stream change or SDR display");
	auto session = ResetRtxVsrSession();
	session = NoteRtxHdrResult(session, RtxVsrBackendResult::Ok);
	session = NoteRtxHdrResult(session, RtxVsrBackendResult::Failed);
	for (auto i = 0; i != 100; ++i) {
		session = NoteRtxHdrResult(session, RtxVsrBackendResult::Ok);
		Check(RtxVsrBlocked(session), "no per-frame retries after HDR failure");
	}
	Check(!RtxVsrBlocked(ResetRtxVsrSession()), "fresh stream may retry");
}

void TestHdrPlan() {
	Check(
		std::string(kRtxVideoHdrPref) == "fishgram/rtx_video_hdr",
		"hdr pref key");
	Check(kRtxVideoHdrDefault, "hdr preference defaults on");
	Check(
		RtxBoolPrefEnabled(false, false, kRtxVideoHdrDefault),
		"missing hdr pref stays on");
	Check(
		!RtxBoolPrefEnabled(true, false, kRtxVideoHdrDefault),
		"stored hdr off stays off");
	Check(
		RtxBoolPrefEnabled(true, true, kRtxVideoHdrDefault),
		"stored hdr on stays on");

	const auto apply = PlanRtxVideoHdr(
		RtxBoolPrefEnabled(false, false, kRtxVideoHdrDefault),
		true,
		false,
		true,
		false,
		false,
		false);
	Check(apply.decision == RtxHdrDecision::ToneMap, "sdr on hdr display");
	Check(
		RtxHdrSkipReasonFor(true, true, false, true, false, false, false)
			== RtxHdrSkipReason::None,
		"hdr reason none");

	const auto sameSize = PlanRtxVideoHdr(
		true, true, false, true, false, false, false);
	Check(
		sameSize.decision == RtxHdrDecision::ToneMap,
		"hdr does not need an upscale");

	const auto off = PlanRtxVideoHdr(
		RtxBoolPrefEnabled(true, false, kRtxVideoHdrDefault),
		true,
		false,
		true,
		false,
		false,
		false);
	Check(off.decision == RtxHdrDecision::Skip, "hdr off skips");
	Check(
		RtxHdrSkipReasonFor(false, true, false, true, false, false, false)
			== RtxHdrSkipReason::Disabled,
		"disabled wins");

	Check(
		PlanRtxVideoHdr(true, false, false, true, false, false, false)
			.decision == RtxHdrDecision::Skip,
		"hdr unsupported skips");
	Check(
		RtxHdrSkipReasonFor(true, false, false, true, false, false, false)
			== RtxHdrSkipReason::Unsupported,
		"unsupported reason");

	Check(
		PlanRtxVideoHdr(true, true, true, true, false, false, false)
			.decision == RtxHdrDecision::Skip,
		"hdr blocked skips");
	Check(
		RtxHdrSkipReasonFor(true, true, true, true, false, false, false)
			== RtxHdrSkipReason::Blocked,
		"blocked reason");

	Check(
		PlanRtxVideoHdr(true, true, false, false, false, false, false)
			.decision == RtxHdrDecision::Skip,
		"sdr display skips");
	Check(
		RtxHdrSkipReasonFor(true, true, false, false, false, false, false)
			== RtxHdrSkipReason::DisplaySdr,
		"display-sdr reason");

	Check(
		PlanRtxVideoHdr(true, true, false, true, true, false, false)
			.decision == RtxHdrDecision::Skip,
		"hdr source skips");
	Check(
		RtxHdrSkipReasonFor(true, true, false, true, true, false, false)
			== RtxHdrSkipReason::SourceHdr,
		"source-hdr reason");

	Check(
		PlanRtxVideoHdr(true, true, false, true, false, true, false)
			.decision == RtxHdrDecision::Skip,
		"rotated skips");
	Check(
		RtxHdrSkipReasonFor(true, true, false, true, false, true, false)
			== RtxHdrSkipReason::Rotated,
		"rotated reason");

	Check(
		PlanRtxVideoHdr(true, true, false, true, false, false, true)
			.decision == RtxHdrDecision::Skip,
		"alpha skips hdr");
	Check(
		RtxHdrSkipReasonFor(true, true, false, true, false, false, true)
			== RtxHdrSkipReason::Alpha,
		"alpha reason");

	Check(
		std::string(RtxHdrSkipReasonName(RtxHdrSkipReason::DisplaySdr))
			== "display-sdr",
		"display-sdr name");
	Check(
		std::string(RtxHdrSkipReasonName(RtxHdrSkipReason::SourceHdr))
			== "source-hdr",
		"source-hdr name");
	Check(
		std::string(RtxHdrSkipReasonName(RtxHdrSkipReason::None)) == "none",
		"none name");

	const auto vsr = PlanRtxVideoSuperResolution(
		true,
		true,
		false,
		{ 1280, 720 },
		{ 3840, 2160 });
	const auto hdr = PlanRtxVideoHdr(
		true, true, false, true, false, false, false);
	Check(vsr.decision == RtxVsrDecision::Upscale, "vsr still upscales");
	Check(hdr.decision == RtxHdrDecision::ToneMap, "hdr runs with vsr");
	Check(vsr.output == RtxVsrSize{ 3840, 2160 }, "vsr size unchanged");

	Check(RtxHdrShortcutAvailable(true, true), "shortcut available");
	Check(!RtxHdrShortcutAvailable(true, false), "shortcut needs hdr display");
	Check(!RtxHdrShortcutAvailable(false, true), "shortcut needs the device");
	Check(!RtxHdrShortcutAvailable(false, false), "shortcut needs both");
}

} // namespace

int main() {
	TestVideoColor();
	TestIndependentViewerScale();
	TestDeviceProbeCache();
	TestSharedToggle();
	TestPrefAndAdapter();
	TestPlan();
	Test720pAndRejectReasons();
	TestFallbackList();
	TestSession();
	TestPackAndBlank();
	TestHdrPlan();
	TestHdrCutouts();
	TestHdrContinuity();
	if (Failed) {
		std::fprintf(stderr, "%d checks failed\n", Failed);
		return 1;
	}
	std::printf("rtx vsr plan tests passed\n");
	return 0;
}
