/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace RestrictedSearch {

enum class ProgressPhase : uint8_t {
	Hidden,
	Indeterminate,
	Determinate,
	Blocked,
};

enum class ProgressBlock : uint8_t {
	None,
	Network,
	FloodWait,
	Timeout,
	Protocol,
};

struct Progress {
	ProgressPhase phase = ProgressPhase::Hidden;
	int completed = 0;
	int total = 0;
	ProgressBlock block = ProgressBlock::None;
	int64_t retryAfterMs = 0;

	[[nodiscard]] bool barVisible() const {
		return phase != ProgressPhase::Hidden;
	}
	// Unknown total is -1 so a blocked search cannot paint a fake 100%.
	[[nodiscard]] int percent() const {
		if (total <= 0) {
			return -1;
		}
		return completed * 100 / total;
	}

	friend bool operator==(const Progress &, const Progress &) = default;
};

struct PreviewKey {
	int64_t date = 0;
	int64_t peer = 0;
	int64_t msg = 0;

	friend bool operator==(const PreviewKey &, const PreviewKey &) = default;
};

[[nodiscard]] inline bool PreviewNewer(
		const PreviewKey &a,
		const PreviewKey &b) {
	if (a.date != b.date) {
		return a.date > b.date;
	}
	if (a.peer != b.peer) {
		return a.peer > b.peer;
	}
	return a.msg > b.msg;
}

[[nodiscard]] inline std::vector<PreviewKey> MergePreviewKeys(
		const std::vector<PreviewKey> &existing,
		const std::vector<PreviewKey> &incoming) {
	auto result = existing;
	auto seen = std::vector<std::pair<int64_t, int64_t>>();
	seen.reserve(result.size() + incoming.size());
	for (const auto &item : result) {
		seen.emplace_back(item.peer, item.msg);
	}
	const auto known = [&](int64_t peer, int64_t msg) {
		return std::find(
			seen.begin(),
			seen.end(),
			std::pair<int64_t, int64_t>(peer, msg)) != seen.end();
	};
	for (const auto &item : incoming) {
		if (known(item.peer, item.msg)) {
			continue;
		}
		seen.emplace_back(item.peer, item.msg);
		const auto at = std::find_if(
			result.begin(),
			result.end(),
			[&](const PreviewKey &have) {
				return PreviewNewer(item, have);
			});
		result.insert(at, item);
	}
	return result;
}

} // namespace RestrictedSearch
