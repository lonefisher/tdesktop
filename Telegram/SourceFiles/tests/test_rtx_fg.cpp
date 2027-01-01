/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "media/streaming/media_streaming_rtx_fg_plan.h"
#include "media/streaming/media_streaming_rtx_nr_plan.h"
#include "media/streaming/media_streaming_rtx_vsr_plan.h"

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

[[nodiscard]] RtxFgClock PlayingClock() {
	auto clock = RtxFgClock();
	clock.enabled = true;
	clock.supported = true;
	clock.fullscreen = true;
	clock.playing = true;
	clock.pair = true;
	clock.windowWidth = 800;
	clock.windowHeight = 600;
	clock.width = 1280;
	clock.height = 720;
	clock.nextWidth = 1280;
	clock.nextHeight = 720;
	clock.previousDisplay = 10000;
	clock.nextDisplay = 10042;
	clock.previousPosition = 5000;
	clock.nextPosition = 5042;
	clock.now = 10021;
	clock.refreshMs = 8;
	return clock;
}

void TestPrefAndSession() {
	Check(
		std::string(kRtxVideoFrameGenerationPref)
			== "fishgram/rtx_video_frame_generation",
		"pref key");
	Check(!kRtxVideoFrameGenerationDefault, "default stays off");
	Check(!RtxFgPrefEnabled(false, false), "missing pref stays off");
	Check(!RtxFgPrefEnabled(true, false), "stored off stays off");
	Check(RtxFgPrefEnabled(true, true), "stored on stays on");

	auto session = ResetRtxFgSession();
	Check(!RtxFgBlocked(session), "fresh session runs");
	session = NoteRtxFgResult(session, RtxFgBackendResult::Failed);
	session = NoteRtxFgResult(session, RtxFgBackendResult::Failed);
	Check(!RtxFgBlocked(session), "two failures stay ready");
	session = NoteRtxFgResult(session, RtxFgBackendResult::Ok);
	Check(session.failures == 0, "success clears failures");
	session = NoteRtxFgResult(session, RtxFgBackendResult::Failed);
	session = NoteRtxFgResult(session, RtxFgBackendResult::Failed);
	session = NoteRtxFgResult(session, RtxFgBackendResult::Failed);
	Check(RtxFgBlocked(session), "third failure blocks");
	Check(
		session.state == RtxFgSessionState::Blocked,
		"budget ends blocked");
	session = NoteRtxFgResult(
		ResetRtxFgSession(),
		RtxFgBackendResult::Unsupported);
	Check(
		session.state == RtxFgSessionState::Unsupported,
		"unsupported sticks");
	Check(
		std::string(RtxFgReasonName(RtxFgReason::GapShort)) == "gap-short",
		"reason name");
}

void TestGates() {
	auto off = PlayingClock();
	off.enabled = RtxFgPrefEnabled(false, false);
	const auto offPlan = PlanRtxFrameGeneration(off);
	Check(offPlan.decision == RtxFgDecision::ShowSource, "default shows source");
	Check(offPlan.reason == RtxFgReason::Off, "default reason is off");
	Check(offPlan.nextWake == 0, "off does not wake");

	auto unsupported = PlayingClock();
	unsupported.supported = false;
	Check(
		PlanRtxFrameGeneration(unsupported).reason == RtxFgReason::Unsupported,
		"unsupported skips");

	auto blocked = PlayingClock();
	blocked.blocked = true;
	Check(
		PlanRtxFrameGeneration(blocked).reason == RtxFgReason::Blocked,
		"blocked skips");

	auto small = PlayingClock();
	small.fullscreen = false;
	small.windowWidth = 960;
	small.windowHeight = 540;
	Check(
		PlanRtxFrameGeneration(small).reason == RtxFgReason::SmallWindow,
		"small window skips");

	auto large = small;
	large.windowWidth = 1280;
	large.windowHeight = 720;
	Check(
		PlanRtxFrameGeneration(large).decision == RtxFgDecision::Interpolate,
		"1280 window interpolates");

	auto paused = PlayingClock();
	paused.playing = false;
	const auto pausedPlan = PlanRtxFrameGeneration(paused);
	Check(pausedPlan.reason == RtxFgReason::NotPlaying, "paused skips");
	Check(pausedPlan.nextWake == 0, "paused does not wake");

	auto alpha = PlayingClock();
	alpha.alpha = true;
	Check(
		PlanRtxFrameGeneration(alpha).reason == RtxFgReason::Alpha,
		"alpha skips");

	auto tiny = PlayingClock();
	tiny.width = 32;
	tiny.height = 32;
	tiny.nextWidth = 32;
	tiny.nextHeight = 32;
	Check(
		PlanRtxFrameGeneration(tiny).reason == RtxFgReason::Size,
		"tiny frame skips");

	auto mismatch = PlayingClock();
	mismatch.nextWidth = 1920;
	Check(
		PlanRtxFrameGeneration(mismatch).reason == RtxFgReason::Size,
		"size mismatch skips");

	auto fourK = PlayingClock();
	fourK.width = 3840;
	fourK.height = 2160;
	fourK.nextWidth = 3840;
	fourK.nextHeight = 2160;
	Check(
		PlanRtxFrameGeneration(fourK).decision == RtxFgDecision::Interpolate,
		"4K frame interpolates");

	auto tooWide = fourK;
	tooWide.width = 4096;
	tooWide.nextWidth = 4096;
	Check(
		PlanRtxFrameGeneration(tooWide).reason == RtxFgReason::Size,
		"over 4K long edge skips");
}

void TestPublishedPair() {
	struct Frame {
		std::int64_t position;
		std::int64_t display;
		std::int64_t displayed;
	};
	constexpr auto unknown = -1000;
	constexpr auto finished = 100000;
	const auto previous = Frame{ 100, 10000, 10001 };
	const auto next = Frame{ 142, 10042, unknown };
	const auto ready = [&](Frame a, Frame b) {
		return RtxFgPairReady(a, b, unknown, finished);
	};
	Check(ready(previous, next), "displayed previous plus published next");
	Check(!ready(next, previous), "reversed pair");
	Check(!ready({ 100, 10000, unknown }, next), "undisplayed previous");
	Check(!ready({ 100, unknown, -1 }, next), "cover has no clock");
	Check(!ready(previous, { 142, 10042, 10042 }), "already displayed next");
	Check(!ready(previous, { 142, unknown, unknown }), "unscheduled next");
	Check(!ready(previous, { finished, 10042, unknown }), "end marker");
	Check(!ready(previous, { unknown, 10042, unknown }), "unknown position");

	for (const auto gap : { 16, 17, 41, 42 }) {
		auto clock = PlayingClock();
		clock.refreshMs = 7;
		clock.nextDisplay = clock.previousDisplay + gap;
		clock.nextPosition = clock.previousPosition + gap;
		clock.now = clock.previousDisplay;
		const auto start = PlanRtxFrameGeneration(clock);
		Check(start.decision == RtxFgDecision::ShowSource, "source paint");
		Check(start.nextWake == clock.now + 7, "143Hz first wake");
		clock.now = start.nextWake;
		Check(PlanRtxFrameGeneration(clock).decision
			== RtxFgDecision::Interpolate, "143Hz intermediate paint");

		clock.generationMs = 11;
		clock.now = clock.previousDisplay;
		const auto early = PlanRtxFrameGeneration(clock);
		Check(early.decision == RtxFgDecision::ShowSource, "source first");
		Check(early.nextWake == clock.now + 1, "slow generator wakes early");
		clock.now = early.nextWake;
		const auto sample = PlanRtxFrameGeneration(clock);
		Check(sample.pictureTime == clock.previousPosition + 7,
			"sample for intended refresh");
		clock.now = clock.nextDisplay - 5;
		Check(PlanRtxFrameGeneration(clock).decision == RtxFgDecision::HoldLast,
			"avoid predicted late sample");
		clock.pair = false;
		clock.waitingSince = clock.now;
		Check(PlanRtxFrameGeneration(clock).nextWake == clock.now + 1,
			"first poll accounts for generation");
		++clock.now;
		Check(PlanRtxFrameGeneration(clock).nextWake == clock.now + 7,
			"stalled pair does not spin");
	}
}

struct Image {
	int value = 0;
	bool isNull() const { return !value; }
};

void TestHold() {
	auto hold = RtxFgHold<Image>();
	auto clock = PlayingClock();
	for (auto offset : { 0, 8, 16, 24, 32, 40 }) {
		clock.now = clock.previousDisplay + offset;
		const auto plan = PlanRtxFrameGeneration(clock);
		const auto sample = (plan.decision == RtxFgDecision::Interpolate)
			? offset
			: 0;
		const auto image = hold.select(plan.decision, 1, 2, { sample });
		Check(image.value == std::min(offset, 32), "42 ms pair stays forward");
	}
	const auto late = RtxFgDecision::HoldLast;
	const auto make = RtxFgDecision::Interpolate;
	Check(hold.select(late, 1, 2, {}).value == 32, "late repaint holds");
	Check(hold.select(late, 1, 3, {}).isNull(), "new next anchor");
	Check(hold.select(late, 1, 2, {}).isNull(), "old pair discarded");
	Check(hold.select(make, 1, 2, {}).isNull(), "failed first sample");
	Check(hold.select(late, 1, 2, {}).isNull(), "no success shows source");
	Check(hold.select(make, 1, 2, { 15 }).value == 15, "success");
	Check(hold.select(make, 1, 2, {}).isNull(), "failed later sample");
	Check(hold.select(late, 1, 2, {}).value == 15, "keep last success");
	Check(hold.select(late, 3, 2, {}).isNull(), "new previous anchor");
	clock.now = clock.previousDisplay + 36;
	clock.generationMs = 7;
	Check(PlanRtxFrameGeneration(clock).decision == late, "lead crosses end");
	clock.now = clock.nextDisplay;
	Check(PlanRtxFrameGeneration(clock).decision == RtxFgDecision::ShowSource,
		"new source due");
	clock.now -= 2;
	clock.playing = false;
	Check(!hold.select(make, 1, 2, { 24 }).isNull(), "before pause");
	Check(hold.select(PlanRtxFrameGeneration(clock).decision, 1, 2, {}).isNull(),
		"pause shows source");
	Check(hold.select(late, 1, 2, {}).isNull(), "pause drops held frame");
	Check(!hold.select(make, 1, 2, { 17 }).isNull(), "before reset");
	hold = {};
	Check(hold.select(late, 1, 2, {}).isNull(), "seek or clip reset");
}

void TestViewerLayers() {
	for (const auto fullscreen : { false, true }) {
		auto clock = PlayingClock();
		clock.fullscreen = fullscreen;
		clock.windowWidth = fullscreen ? 960 : 1600;
		const auto size = RtxVsrSize{ clock.width, clock.height };
		const auto display = ViewerDisplaySize(
			size,
			{ clock.windowWidth, 900 },
			1.,
			fullscreen ? 0. : 1.);
		Check(display.width == (fullscreen ? 960 : 1280), "viewer scale");
		const auto plan = PlanRtxFrameGeneration(clock);
		Check(plan.decision == RtxFgDecision::Interpolate, "generated sample");
		const auto generated = Image{ int(plan.pictureTime) };
		const auto nr = RtxNrViewerAllows(fullscreen, clock.windowWidth);
		Check(nr, "NR in large window or fullscreen");
		for (const auto controls : { false, true, true, false }) {
			auto calls = std::string();
			const auto result = ComposeRtxHdr({ true, nr, controls }, [&] {
				calls += 'V';
				Check(RtxViewerTarget(size) == RtxVsrSize{ 2560, 1440 },
					"VSR processes the generated sample at 2x");
				return Image{ generated.value + 1 };
			}, [&](Image image) {
				calls += 'N';
				Check(image.value == generated.value + 1, "NR sees VSR");
				return Image{ image.value + 1 };
			}, [&](Image image, bool toneMapOnly) {
				calls += 'H';
				Check(toneMapOnly && image.value == generated.value + 2,
					"HDR consumes the cleaned sample without upscaling twice");
				return true;
			});
			Check(calls == "VNH", "one pass per effect");
			Check(result.value == (controls ? generated.value + 2 : 0),
				"only visible cutouts expose the cleaned base");
		}
		clock.pair = false;
		const auto seek = PlanRtxFrameGeneration(clock);
		Check(seek.decision == RtxFgDecision::ShowSource
			&& seek.reason == RtxFgReason::Pair, "seek waits for a new pair");
	}
}

void TestTimingAndSync() {
	const auto mid = PlanRtxFrameGeneration(PlayingClock());
	Check(mid.decision == RtxFgDecision::Interpolate, "24fps midpoint interpolates");
	Check(mid.timestep > 0.49f && mid.timestep < 0.51f, "midpoint timestep");
	Check(mid.pictureTime == 5021, "picture time is halfway");
	Check(
		RtxFgPlaybackPosition(5000, mid) == 5000,
		"playback stays on the source frame");
	Check(mid.pictureTime != RtxFgPlaybackPosition(5000, mid), "picture is not the clock");
	Check(mid.nextWake == 10029, "wake one refresh later");
	Check(mid.nextWake < 10042, "wake stays before the source frame");

	auto sixty = PlayingClock();
	sixty.previousDisplay = 0;
	sixty.nextDisplay = 33;
	sixty.previousPosition = 0;
	sixty.nextPosition = 33;
	sixty.now = 16;
	sixty.refreshMs = 16;
	const auto half = PlanRtxFrameGeneration(sixty);
	Check(half.decision == RtxFgDecision::Interpolate, "30fps on 60Hz interpolates");
	Check(half.nextWake == 32, "60Hz wake before the next source frame");
	Check(half.nextWake < sixty.nextDisplay, "wake does not pass the source frame");

	auto smooth = PlayingClock();
	smooth.previousDisplay = 0;
	smooth.nextDisplay = 8;
	smooth.previousPosition = 0;
	smooth.nextPosition = 8;
	smooth.now = 4;
	smooth.refreshMs = 8;
	Check(
		PlanRtxFrameGeneration(smooth).reason == RtxFgReason::GapShort,
		"already at refresh skips");

	auto cut = PlayingClock();
	cut.nextDisplay = cut.previousDisplay + 1000;
	cut.nextPosition = cut.previousPosition + 1000;
	cut.now = cut.previousDisplay + 100;
	const auto cutPlan = PlanRtxFrameGeneration(cut);
	Check(cutPlan.reason == RtxFgReason::GapLong, "long gap skips");
	Check(cutPlan.nextWake == 0, "long gap does not poll");

	auto early = PlayingClock();
	early.now = 10002;
	const auto earlyPlan = PlanRtxFrameGeneration(early);
	Check(earlyPlan.decision == RtxFgDecision::ShowSource, "near the start shows source");
	Check(earlyPlan.reason == RtxFgReason::Endpoint, "near the start is an endpoint");
	Check(earlyPlan.nextWake == 10010, "endpoint still wakes for a later sample");

	auto late = PlayingClock();
	late.now = 10040;
	const auto latePlan = PlanRtxFrameGeneration(late);
	Check(latePlan.reason == RtxFgReason::Endpoint, "near the end is an endpoint");
	Check(latePlan.nextWake == 0, "no wake once the source frame is due");

	auto outside = PlayingClock();
	outside.now = 10042;
	Check(
		PlanRtxFrameGeneration(outside).reason == RtxFgReason::Endpoint,
		"at the source time shows source");

	for (std::int64_t now = 10001; now < 10042; ++now) {
		auto clock = PlayingClock();
		clock.now = now;
		const auto plan = PlanRtxFrameGeneration(clock);
		Check(
			plan.nextWake == 0 || plan.nextWake < clock.nextDisplay,
			"sweep wake stays before the source frame");
		Check(
			RtxFgPlaybackPosition(clock.previousPosition, plan)
				== clock.previousPosition,
			"sweep clock stays put");
		if (plan.decision == RtxFgDecision::Interpolate) {
			Check(
				plan.pictureTime > clock.previousPosition
					&& plan.pictureTime < clock.nextPosition,
				"picture time stays between the source frames");
		}
	}

	auto waiting = PlayingClock();
	waiting.pair = false;
	waiting.waitingSince = 10000;
	waiting.now = 10008;
	const auto wait = PlanRtxFrameGeneration(waiting);
	Check(wait.reason == RtxFgReason::Pair, "missing pair waits");
	Check(wait.nextWake == 10016, "missing pair polls");
	waiting.now = 10000 + kRtxFgMaxGapMs;
	Check(
		PlanRtxFrameGeneration(waiting).nextWake == 0,
		"stalled pair stops polling");

	Check(RtxFgRefreshMs(0) == kRtxFgDefaultRefreshMs, "missing refresh");
	Check(RtxFgRefreshMs(1) == kRtxFgMinRefreshMs, "refresh floor");
	Check(RtxFgRefreshMs(200) == kRtxFgMaxRefreshMs, "refresh cap");
	Check(RtxFgViewerQualifies(true, 100, 100), "fullscreen qualifies");
	Check(!RtxFgViewerQualifies(false, 1279, 800), "1279 does not qualify");
}

} // namespace

int main() {
	TestPrefAndSession();
	TestGates();
	TestPublishedPair();
	TestHold();
	TestViewerLayers();
	TestTimingAndSync();
	if (Failed) {
		std::fprintf(stderr, "%d checks failed\n", Failed);
		return 1;
	}
	std::printf("ok\n");
	return 0;
}
