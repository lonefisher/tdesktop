/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/global_media/info_global_media_provider.h"
#include "info/global_media/global_media_query_cache.h"
#include "info/global_media/restricted_global_media_pagination.h"

#include "apiwrap.h"
#include "data/data_search_controller.h"
#include "base/algorithm.h"
#include "core/application.h"
#include "data/data_document.h"
#include "data/data_session.h"
#include "history/history.h"
#include "main/main_session_settings.h"
#include "history/history_item.h"
#include "history/history_item_helpers.h"
#include "info/media/info_media_list_section.h"
#include "info/media/info_media_provider.h"
#include "info/media/info_media_widget.h"
#include "info/info_controller.h"
#include "lang/lang_keys.h"
#include "layout/layout_selection.h"
#include "main/main_account.h"
#include "main/main_session.h"
#include "storage/storage_shared_media.h"
#include "ui/text/format_song_document_name.h"
#include "ui/ui_utility.h"

namespace Info::GlobalMedia {
namespace {

constexpr auto kPreloadedScreensCount = 4;
constexpr auto kPreloadedScreensCountFull
	= kPreloadedScreensCount + 1 + kPreloadedScreensCount;

} // namespace

GlobalMediaSlice::GlobalMediaSlice(
	Key key,
	std::vector<Data::MessagePosition> items,
	std::optional<int> fullCount,
	int skippedAfter,
	std::optional<int> skippedBefore)
: _key(key)
, _items(std::move(items))
, _fullCount(fullCount)
, _skippedAfter(skippedAfter)
, _skippedBefore(skippedBefore) {
}

std::optional<int> GlobalMediaSlice::fullCount() const {
	return _fullCount;
}

std::optional<int> GlobalMediaSlice::skippedBefore() const {
	return _skippedBefore ? _skippedBefore : (_fullCount
		? int(*_fullCount - _skippedAfter - _items.size())
		: std::optional<int>());
}

std::optional<int> GlobalMediaSlice::skippedAfter() const {
	return _skippedAfter;
}

std::optional<int> GlobalMediaSlice::indexOf(Value position) const {
	const auto it = ranges::find(_items, position);
	return (it != end(_items))
		? std::make_optional(int(it - begin(_items)))
		: std::nullopt;
}

int GlobalMediaSlice::size() const {
	return _items.size();
}

GlobalMediaSlice::Value GlobalMediaSlice::operator[](int index) const {
	Expects(index >= 0 && index < size());

	return _items[index];
}

std::optional<int> GlobalMediaSlice::distance(
		const Key &a,
		const Key &b) const {
	const auto i = indexOf(a.aroundId);
	const auto j = indexOf(b.aroundId);
	return (i && j) ? std::make_optional(*j - *i) : std::nullopt;
}

std::optional<GlobalMediaSlice::Value> GlobalMediaSlice::nearest(
		Value position) const {
	if (_items.empty()) {
		return std::nullopt;
	}

	const auto it = ranges::lower_bound(
		_items,
		position,
		std::greater<>{});

	if (it == end(_items)) {
		return _items.back();
	} else if (it == begin(_items)) {
		return _items.front();
	}
	return *it;
}

const std::vector<GlobalMediaSlice::Value> &GlobalMediaSlice::items() const {
	return _items;
}

Provider::Provider(not_null<AbstractController*> controller)
: _controller(controller)
, _session(&controller->session())
, _type(_controller->section().mediaType())
, _onlyForwardable(_controller->key().globalMediaOnlyForwardable())
, _restrictedSearchEnabled(_session->settings().restrictedGlobalSearchEnabled())
, _slice(sliceKey(_aroundId)) {
	_controller->session().data().itemRemoved(
	) | rpl::on_next([this](auto item) {
		itemRemoved(item);
	}, _lifetime);

	style::PaletteChanged(
	) | rpl::on_next([=] {
		for (auto &layout : _layouts) {
			layout.second.item->invalidateCache();
		}
	}, _lifetime);
}

Provider::~Provider() {
	if (_restrictedSearch) {
		_restrictedSearch->cancel();
	}
	// _controller may be destroyed already, if the widget owning it was
	// destroyed before its (QWidget-)child list widget owning this.
	for (auto &entry : _totalLists) {
		auto &list = entry.second;
		if (list.requestId) {
			_session->api().request(list.requestId).cancel();
		}
	}
}

Provider::Type Provider::type() {
	return _type;
}

bool Provider::hasSelectRestriction() {
	return true;
}

rpl::producer<bool> Provider::hasSelectRestrictionChanges() {
	return rpl::never<bool>();
}

bool Provider::sectionHasFloatingHeader() {
	switch (_type) {
	case Type::Photo:
	case Type::GIF:
	case Type::Video:
	case Type::RoundFile:
	case Type::RoundVoiceFile:
	case Type::MusicFile:
		return false;
	case Type::File:
	case Type::Link:
		return true;
	}
	Unexpected("Type in HasFloatingHeader()");
}

QString Provider::sectionTitle(not_null<const BaseLayout*> item) {
	return QString();
}

bool Provider::sectionItemBelongsHere(
		not_null<const BaseLayout*> item,
		not_null<const BaseLayout*> previous) {
	return true;
}

bool Provider::isPossiblyMyItem(not_null<const HistoryItem*> item) {
	return item->media() != nullptr;
}

std::optional<int> Provider::fullCount() {
	return _sliceSnapshot
		? _sliceSnapshot->exactTotal
		: std::nullopt;
}

void Provider::restart() {
	_viewerLifetime.destroy();
	_layouts.clear();
	++_generation;
	_aroundId = Data::MaxMessagePosition;
	_idsLimit = kMinimalIdsLimit;
	_slice = GlobalMediaSlice(sliceKey(_aroundId));
	_sliceSnapshot = std::nullopt;
	_edgeRequest = std::nullopt;
	_restrictedSearchPartial = false;
	_restrictedSearchPreviewShown = false;
	_restrictedSearchPending = false;
	_restrictedSearchPagePending = false;
	_restrictedSearchHasMore = true;
	_restrictedSearchRetryAfter = 0;
	_restrictedSearchProgress = {};
	if (_restrictedSearch) {
		_restrictedSearch->cancel();
	}
	const auto restricted = _session->settings().restrictedGlobalSearchEnabled();
	const auto modeChanged = (_restrictedSearchEnabled != restricted);
	_restrictedSearchEnabled = restricted;
	auto waiters = RestartQueryCaches(_totalLists, modeChanged, [=](auto id) {
		_session->api().request(id).cancel();
	});
	if (modeChanged) {
		_seenIds.clear();
	}
	for (auto &callback : waiters) {
		callback();
	}
	refreshViewer();
}

void Provider::checkPreload(
		QSize viewport,
		not_null<BaseLayout*> topLayout,
		not_null<BaseLayout*> bottomLayout,
		bool preloadTop,
		bool preloadBottom) {
	const auto visibleWidth = viewport.width();
	const auto visibleHeight = viewport.height();
	const auto preloadedHeight = kPreloadedScreensCountFull * visibleHeight;
	const auto minItemHeight = Media::MinItemHeight(_type, visibleWidth);
	const auto preloadedCount = preloadedHeight / minItemHeight;
	const auto preloadIdsLimitMin = (preloadedCount / 2) + 1;
	const auto preloadIdsLimit = preloadIdsLimitMin
		+ (visibleHeight / minItemHeight);
	const auto after = _slice.skippedAfter();
	const auto topLoaded = after && (*after == 0);
	const auto before = _slice.skippedBefore();
	const auto bottomLoaded = before && (*before == 0);
	if (_restrictedSearch && _session->settings()
		.restrictedGlobalSearchEnabled()) {
		if (_restrictedSearchHasMore
			&& _restrictedSearch->active()
			&& Pagination::ShouldRequestOlderPage(
				preloadTop,
				preloadBottom,
				_restrictedSearchHasMore,
				_restrictedSearchPagePending)) {
			_restrictedSearchPending = true;
			_restrictedSearchPagePending = true;
			_restrictedSearch->requestMore();
		}
		return;
	}

	const auto minScreenDelta = kPreloadedScreensCount
		- Media::kPreloadIfLessThanScreens;
	const auto minUniversalIdDelta = (minScreenDelta * visibleHeight)
		/ minItemHeight;
	const auto preloadAroundItem = [=](
			not_null<BaseLayout*> layout,
			EdgeRequestKey::Direction direction) {
		auto preloadRequired = false;
		const auto aroundId = layout->getItem()->position();
		if (!preloadRequired) {
			preloadRequired = (_idsLimit < preloadIdsLimitMin);
		}
		if (!preloadRequired) {
			auto delta = _slice.distance(
				sliceKey(_aroundId),
				sliceKey(aroundId));
			Assert(delta != std::nullopt);
			preloadRequired = (std::abs(*delta) >= minUniversalIdDelta);
		}
		if (preloadRequired) {
			const auto key = EdgeRequestKey{
				.generation = _generation,
				.direction = direction,
				.aroundId = aroundId,
			};
			if (_edgeRequest == key) {
				return;
			}
			_edgeRequest = key;
			_idsLimit = preloadIdsLimit;
			_aroundId = aroundId;
			refreshViewer();
		}
	};

	if (preloadTop && !topLoaded) {
		preloadAroundItem(topLayout, EdgeRequestKey::Direction::Top);
	} else if (preloadBottom && !bottomLoaded) {
		preloadAroundItem(bottomLayout, EdgeRequestKey::Direction::Bottom);
	}
}

rpl::producer<Provider::SliceUpdate> Provider::source(
		Type type,
		Data::MessagePosition aroundId,
		QString query,
		uint64 generation,
		int limitBefore,
		int limitAfter) {
	Expects(_type == type);

	return [=](auto consumer) {
		auto lifetime = rpl::lifetime();

		struct State : base::has_weak_ptr {
			Fn<void()> pushAndLoadMore;
		};
		const auto state = lifetime.make_state<State>();
		const auto guard = base::make_weak(state);

		state->pushAndLoadMore = [=] {
			if (_generation != generation || _totalListQuery != query) {
				return;
			}
			auto result = fillRequest(
				query,
				aroundId,
				limitBefore,
				limitAfter);

			// May destroy 'state' by calling source() with different args.
			// 'state' owns this lambda, so every capture, 'guard' included,
			// would be read from freed memory afterwards. Keep the ones
			// used below on the stack.
			const auto that = this;
			const auto weak = guard;
			const auto pushedQuery = query;
			const auto pushedGeneration = generation;

			consumer.put_next(SliceUpdate{
				query,
				generation,
				std::move(result.slice),
			});

			if (!weak) {
				return;
			}
			// The list could have been rehashed inside put_next().
			const auto list = that->listForQuery(pushedQuery);
			if (QueryPageCanLoad(*list) && result.notEnough) {
				that->requestMore(pushedQuery, pushedGeneration, [weak] {
					if (weak) {
						weak->pushAndLoadMore();
					}
				});
			}
		};
		state->pushAndLoadMore();

		return lifetime;
	};
}

void Provider::requestMore(
		const QString &query,
		uint64 generation,
		Fn<void()> loaded) {
	if (_generation != generation || _totalListQuery != query) {
		return;
	}
	if (_restrictedSearch && _session->settings()
		.restrictedGlobalSearchEnabled()) {
		const auto list = listForQuery(query);
		if (!_restrictedSearch->active() || !_restrictedSearchHasMore) {
			loaded();
		} else {
			list->requestWaiters.push_back(std::move(loaded));
		}
		if (_restrictedSearch->active()
			&& _restrictedSearchHasMore
			&& !_restrictedSearchPagePending) {
			_restrictedSearchPending = true;
			_restrictedSearchPagePending = true;
			_restrictedSearch->requestMore();
		}
		return;
	}
	const auto list = listForQuery(query);
	if (list->failed) {
		return;
	}
	if (list->loaded) {
		loaded();
		return;
	}
	list->requestWaiters.push_back(std::move(loaded));
	if (list->requestId) {
		return;
	}

	const auto requestPosition = list->offsetPosition;
	const auto requestRate = list->offsetRate;
	const auto cursor = RequestCursor{
		.position = requestPosition,
		.rate = requestRate,
	};
	if (ranges::contains(list->requestCursors, cursor)) {
		list->loaded = true;
		list->fullCount = int(list->list.size());
		auto waiters = base::take(list->requestWaiters);
		for (auto &callback : waiters) {
			callback();
		}
		return;
	}
	list->requestCursors.push_back(cursor);
	const auto token = ++list->requestToken;
	const auto done = [=](const Api::GlobalMediaResult &result) {
		if (_generation != generation) {
			return;
		}
		const auto list = listForQuery(query);
		if (list->requestToken != token) {
			return;
		}
		if (!CompleteQueryRequest(
				*list,
				result.failed,
				!result.offsetPosition || !result.offsetRate)) {
			auto waiters = base::take(list->requestWaiters);
			for (auto &callback : waiters) {
				callback();
			}
			return;
		}
		if (result.offsetPosition) {
			list->filteredCount += result.filteredCount;
			list->list.reserve(
				list->list.size() + result.messageIds.size());
			for (const auto &position : result.messageIds) {
				if (list->ids.contains(position.fullId)) {
					continue;
				}
				list->ids.emplace(position.fullId);
				_seenIds.emplace(position.fullId);
				list->list.push_back(position);
			}
			ranges::sort(list->list, std::greater<>());
			list->offsetPosition = result.offsetPosition;
			list->offsetRate = result.offsetRate;
		}
		list->fullCount = list->loaded
			? int(list->list.size())
			: std::max(
				result.fullCount - list->filteredCount,
				int(list->list.size()));

		auto waiters = base::take(list->requestWaiters);
		for (auto &callback : waiters) {
			callback();
		}
	};
	list->requestId = _controller->session().api().requestGlobalMedia(
		_type,
		query,
		requestRate,
		requestPosition,
		_onlyForwardable,
		done);
}

Provider::FillResult Provider::fillRequest(
		const QString &query,
		Data::MessagePosition aroundId,
		int limitBefore,
		int limitAfter) {
	const auto list = listForQuery(query);
	const auto i = ranges::lower_bound(
		list->list,
		aroundId,
		std::greater<>());
	const auto hasAfter = int(i - begin(list->list));
	const auto hasBefore = int(end(list->list) - i);
	const auto takeAfter = std::min(limitAfter, hasAfter);
	const auto takeBefore = std::min(limitBefore, hasBefore);
	const auto fullCount = std::max(
		list->fullCount,
		int(list->list.size()));
	auto messages = std::vector<Data::MessagePosition>{
		i - takeAfter,
		i + takeBefore,
	};
	return FillResult{
		.slice = GlobalMediaSlice(
			GlobalMediaKey{ aroundId },
			std::move(messages),
			((!list->list.empty() || list->loaded)
				? fullCount
				: std::optional<int>()),
			hasAfter - takeAfter),
		.notEnough = (takeBefore < limitBefore),
	};
}

std::optional<GlobalMediaSliceSnapshot> Provider::makeSnapshot(
		const SliceUpdate &update) const {
	if (update.query != _totalListQuery
		|| update.generation != _generation) {
		return std::nullopt;
	}
	const auto fullCount = update.slice.fullCount();
	const auto skippedAfter = update.slice.skippedAfter();
	const auto skippedBefore = update.slice.skippedBefore();
	const auto restricted = _session->settings()
		.restrictedGlobalSearchEnabled();
	const auto cached = _totalLists.find(update.query);
	if (!restricted && cached != end(_totalLists) && cached->second.failed) {
		return GlobalMediaSliceSnapshot{
			.query = update.query,
			.generation = update.generation,
			.fullCount = cached->second.fullCount,
			.skippedAfter = skippedAfter.value_or(0),
			.skippedBefore = skippedBefore.value_or(1),
			.loadedCount = int(cached->second.list.size()),
			.hasMore = true,
			.partial = true,
			.positions = update.slice.items(),
			.error = Api::RestrictedGlobalSearchCoordinator::ErrorKind::Network,
		};
	}
	if (restricted) {
		if (!skippedAfter || !skippedBefore) {
			return std::nullopt;
		}
		const auto list = _totalLists.find(update.query);
		if (list == end(_totalLists)) {
			return std::nullopt;
		}
		return GlobalMediaSliceSnapshot{
			.query = update.query,
			.generation = update.generation,
			.fullCount = fullCount.value_or(-1),
			.skippedAfter = *skippedAfter,
			.skippedBefore = *skippedBefore,
			.fullyLoaded = list->second.loaded,
			.exactTotal = fullCount,
			.loadedCount = int(list->second.list.size()),
			.hasMore = !list->second.loaded,
			.partial = _restrictedSearchPartial,
			.retryAfter = _restrictedSearchRetryAfter,
			.positions = update.slice.items(),
		};
	}
	if (!fullCount
		|| !skippedAfter
		|| !skippedBefore
		|| *fullCount < 0
		|| *skippedAfter < 0
		|| *skippedBefore < 0
		|| *skippedAfter + update.slice.size() + *skippedBefore
			!= *fullCount) {
		return std::nullopt;
	}

	auto ids = base::flat_set<FullMsgId>();
	const auto &positions = update.slice.items();
	for (auto i = 0, count = int(positions.size()); i != count; ++i) {
		if (ids.contains(positions[i].fullId)
			|| (i > 0 && !(positions[i - 1] > positions[i]))) {
			return std::nullopt;
		}
		ids.emplace(positions[i].fullId);
	}
	const auto list = _totalLists.find(update.query);
	if (list == end(_totalLists)) {
		return std::nullopt;
	}
	return GlobalMediaSliceSnapshot{
		.query = update.query,
		.generation = update.generation,
		.fullCount = *fullCount,
		.skippedAfter = *skippedAfter,
		.skippedBefore = *skippedBefore,
		.fullyLoaded = list->second.loaded,
		.positions = positions,
	};
}

void Provider::refreshViewer() {
	_viewerLifetime.destroy();
	const auto generation = _generation;
	_controller->searchQueryValue(
	) | rpl::take(1
	) | rpl::map([=](QString query) {
		if (generation != _generation) {
			return rpl::producer<SliceUpdate>();
		}
		_totalListQuery = query;
		if (_controller->session().settings().restrictedGlobalSearchEnabled()) {
			startRestrictedSearch(query, generation);
			return rpl::producer<SliceUpdate>([=](auto consumer) {
				auto lifetime = rpl::lifetime();
				return lifetime;
			});
		}
		if (_restrictedSearch) {
			_restrictedSearch->cancel();
		}
		return source(
			_type,
			sliceKey(_aroundId).aroundId,
			query,
			generation,
			_idsLimit,
			_idsLimit);
	}) | rpl::flatten_latest(
	) | rpl::on_next([=](SliceUpdate &&update) {
		auto snapshot = makeSnapshot(update);
		if (!snapshot) {
			return;
		}
		_slice = std::move(update.slice);
		if (auto nearest = _slice.nearest(_aroundId)) {
			_aroundId = *nearest;
		}
		_sliceSnapshot = std::move(snapshot);
		_refreshed.fire({});
	}, _viewerLifetime);
}

void Provider::startRestrictedSearch(
		const QString &query,
		uint64 generation) {
	if (!_restrictedSearch) {
		_restrictedSearch = std::make_unique<
			Api::RestrictedGlobalSearchCoordinator>(_session);
	}
	_restrictedSearchFirstPage = true;
	_restrictedSearchPreviewShown = false;
	_restrictedSearchPending = true;
	_restrictedSearchPagePending = true;
	_restrictedSearchHasMore = true;
	_restrictedSearchProgress = {};
	_restrictedSearchProgress.phase
		= RestrictedSearch::ProgressPhase::Indeterminate;
	const auto flags = MTP_flags(
		MTPmessages_SearchGlobal::Flag::f_folder_id);
	const auto filter = Api::PrepareSearchFilter(_type);
	const auto rawPageSize = 100;
	const auto requestData = MTPmessages_SearchGlobal(
		flags,
		MTP_int(0),
		MTPInputChannel(),
		MTP_string(query),
		filter,
		MTP_int(0),
		MTP_int(0),
		MTP_int(0),
		MTP_inputPeerEmpty(),
		MTP_int(0),
		MTP_int(rawPageSize));
	auto search = Api::RestrictedGlobalSearchCoordinator::Query{
		.request = requestData,
		.flags = flags.v,
		.folderId = 0,
		.community = nullptr,
		.text = query,
		.filter = filter,
		.minDate = 0,
		.maxDate = 0,
		.rawPageSize = rawPageSize,
		.pageSize = 100,
		.uniquePerPeer = false,
		.onlyForwardable = _onlyForwardable,
		.officialDelay = 0,
		.supplementDelay = 0,
	};
	_restrictedSearch->start(
		std::move(search),
		[=](Api::RestrictedGlobalSearchCoordinator::Page page) {
			restrictedSearchPage(query, generation, std::move(page));
		},
		[=](std::vector<Data::MessagePosition> positions) {
			restrictedSearchPreview(query, generation, positions);
		},
		[=](Api::RestrictedGlobalSearchCoordinator::Progress progress) {
			restrictedSearchProgress(query, generation, std::move(progress));
		});
}

auto Provider::restrictedSearchProgress() const
-> Api::RestrictedGlobalSearchCoordinator::Progress {
	return _restrictedSearchProgress;
}

void Provider::restrictedSearchPreview(
		QString query,
		uint64 generation,
		const std::vector<Data::MessagePosition> &positions) {
	if (_generation != generation || _totalListQuery != query) {
		return;
	}
	auto list = listForQuery(query);
	if (_restrictedSearchFirstPage && !_restrictedSearchPreviewShown) {
		list->list.clear();
		list->ids.clear();
		_seenIds.clear();
	}
	_restrictedSearchPreviewShown = true;
	for (const auto &position : positions) {
		if (list->ids.emplace(position.fullId).second) {
			_seenIds.emplace(position.fullId);
			list->list.push_back(position);
		}
	}
	ranges::sort(list->list, std::greater<>());
	publishRestrictedSnapshot(
		query,
		generation,
		true,
		std::nullopt,
		int(list->list.size()),
		Api::RestrictedGlobalSearchCoordinator::ErrorKind::None);
}

void Provider::restrictedSearchProgress(
		QString query,
		uint64 generation,
		Api::RestrictedGlobalSearchCoordinator::Progress progress) {
	if (_generation != generation || _totalListQuery != query) {
		return;
	}
	_restrictedSearchProgress = progress;
	if (_sliceSnapshot) {
		_sliceSnapshot->progress = progress;
	}
	_refreshed.fire({});
}

void Provider::publishRestrictedSnapshot(
		const QString &query,
		uint64 generation,
		bool hasMore,
		std::optional<int> exactTotal,
		int loadedCount,
		Api::RestrictedGlobalSearchCoordinator::ErrorKind error) {
	auto list = listForQuery(query);
	const auto skipped = Pagination::MakeSkippedCounts(
		0,
		int(list->list.size()),
		exactTotal,
		hasMore);
	const auto update = SliceUpdate{
		.query = query,
		.generation = generation,
		.slice = GlobalMediaSlice(
			sliceKey(Data::MaxMessagePosition),
			list->list,
			exactTotal,
			skipped.after,
			skipped.before),
	};
	_slice = update.slice;
	_sliceSnapshot = GlobalMediaSliceSnapshot{
		.query = query,
		.generation = generation,
		.fullCount = exactTotal.value_or(0),
		.skippedAfter = skipped.after,
		.skippedBefore = skipped.before,
		.fullyLoaded = !hasMore,
		.exactTotal = exactTotal,
		.loadedCount = loadedCount,
		.hasMore = hasMore,
		.partial = _restrictedSearchPartial,
		.retryAfter = _restrictedSearchRetryAfter,
		.positions = list->list,
		.error = error,
		.progress = _restrictedSearchProgress,
	};
	_refreshed.fire({});
}

void Provider::restrictedSearchPage(
		QString query,
		uint64 generation,
		Api::RestrictedGlobalSearchCoordinator::Page page) {
	if (_generation != generation || _totalListQuery != query) {
		return;
	}
	_restrictedSearchPending = false;
	_restrictedSearchPagePending = false;
	_restrictedSearchHasMore = page.hasMore;
	auto list = listForQuery(query);
	for (const auto &position : page.messageIds) {
		if (list->ids.emplace(position.fullId).second) {
			_seenIds.emplace(position.fullId);
			list->list.push_back(position);
		}
	}
	ranges::sort(list->list, std::greater<>());
	list->loaded = !page.hasMore;
	list->fullCount = page.exactTotal.value_or(0);
	_restrictedSearchPartial = page.coverage
		== Api::RestrictedGlobalSearchCoordinator::Coverage::Partial;
	_restrictedSearchRetryAfter = page.retryAfter;
	if (_restrictedSearchFirstPage && !_restrictedSearchPreviewShown) {
		list->list.clear();
		list->ids.clear();
		_seenIds.clear();
		for (const auto &position : page.messageIds) {
			if (list->ids.emplace(position.fullId).second) {
				_seenIds.emplace(position.fullId);
				list->list.push_back(position);
			}
		}
		ranges::sort(list->list, std::greater<>());
	}
	_restrictedSearchFirstPage = false;
	list->loaded = !page.hasMore;
	list->fullCount = page.exactTotal.value_or(0);
	const auto skipped = Pagination::MakeSkippedCounts(
		0,
		int(list->list.size()),
		page.exactTotal,
		page.hasMore);
	const auto update = SliceUpdate{
		.query = query,
		.generation = generation,
		.slice = GlobalMediaSlice(
			sliceKey(Data::MaxMessagePosition),
			list->list,
			page.exactTotal,
			skipped.after,
			skipped.before),
	};
	_slice = update.slice;
	_sliceSnapshot = GlobalMediaSliceSnapshot{
		.query = query,
		.generation = generation,
		.fullCount = page.exactTotal.value_or(0),
		.skippedAfter = skipped.after,
		.skippedBefore = skipped.before,
		.fullyLoaded = !page.hasMore,
		.exactTotal = page.exactTotal,
		.loadedCount = page.loadedCount,
		.hasMore = page.hasMore,
		.partial = _restrictedSearchPartial,
		.retryAfter = page.retryAfter,
		.positions = list->list,
		.error = page.error,
		.progress = _restrictedSearchProgress,
	};
	_refreshed.fire({});
	auto waiters = base::take(list->requestWaiters);
	for (auto &callback : waiters) {
		callback();
	}
}

rpl::producer<> Provider::refreshed() {
	return _refreshed.events();
}

bool Provider::anchorWhileAtTop() {
	const auto skippedAfter = _slice.skippedAfter();
	return !skippedAfter || (*skippedAfter != 0);
}

auto Provider::sliceSnapshot() const
-> const std::optional<GlobalMediaSliceSnapshot> & {
	return _sliceSnapshot;
}

bool Provider::restrictedSearchLoading() const {
	return _restrictedSearchPending;
}

bool Provider::restrictedSearchRetryable() const {
	if (!_restrictedSearchEnabled) {
		const auto list = _totalLists.find(_totalListQuery);
		return list != end(_totalLists)
			&& list->second.failed
			&& !list->second.requestId;
	}
	return _restrictedSearchPartial && _restrictedSearch
		&& !_restrictedSearchPending
		&& !_restrictedSearchHasMore
		&& !_restrictedSearch->cooldownLeft();
}

std::optional<int> Provider::restrictedSearchLoadedCount() const {
	return _sliceSnapshot
		? std::make_optional(_sliceSnapshot->loadedCount)
		: std::nullopt;
}

crl::time Provider::restrictedSearchCooldown() const {
	return (_restrictedSearchEnabled && _restrictedSearch)
		? _restrictedSearch->cooldownLeft()
		: crl::time(0);
}

void Provider::retryRestrictedSearch() {
	if (!_restrictedSearchEnabled) {
		if (RetryQueryRequest(*listForQuery(_totalListQuery))) {
			_edgeRequest = std::nullopt;
			const auto query = _totalListQuery;
			const auto generation = _generation;
			requestMore(query, generation, [=] {
				if (_generation == generation && _totalListQuery == query) {
					refreshViewer();
				}
			});
		}
		return;
	}
	if (!restrictedSearchRetryable()) {
		return;
	}
	_restrictedSearchFirstPage = true;
	_restrictedSearchPreviewShown = false;
	_restrictedSearchPending = true;
	_restrictedSearchPagePending = true;
	_restrictedSearchHasMore = true;
	_restrictedSearchProgress.phase
		= RestrictedSearch::ProgressPhase::Indeterminate;
	_restrictedSearch->retry();
}

std::vector<Media::ListSection> Provider::fillSections(
		not_null<Overview::Layout::Delegate*> delegate) {
	markLayoutsStale();
	const auto guard = gsl::finally([&] { clearStaleLayouts(); });

	auto result = std::vector<Media::ListSection>();
	result.emplace_back(_type, sectionDelegate());
	auto &section = result.back();
	for (auto i = 0, count = int(_slice.size()); i != count; ++i) {
		auto position = _slice[i];
		if (auto layout = getLayout(position.fullId, delegate)) {
			section.addItem(layout);
		}
	}
	if (section.empty()) {
		result.pop_back();
	}
	return result;
}

void Provider::markLayoutsStale() {
	for (auto &layout : _layouts) {
		layout.second.stale = true;
	}
}

void Provider::clearStaleLayouts() {
	for (auto i = _layouts.begin(); i != _layouts.end();) {
		if (i->second.stale) {
			_layoutRemoved.fire(i->second.item.get());
			i = _layouts.erase(i);
		} else {
			++i;
		}
	}
}

Provider::List *Provider::listForQuery(const QString &query) {
	return &_totalLists[query];
}

rpl::producer<not_null<Media::BaseLayout*>> Provider::layoutRemoved() {
	return _layoutRemoved.events();
}

Media::BaseLayout *Provider::lookupLayout(
		const HistoryItem *item) {
	const auto i = _layouts.find(item ? item->fullId() : FullMsgId());
	return (i != _layouts.end()) ? i->second.item.get() : nullptr;
}

bool Provider::isMyItem(not_null<const HistoryItem*> item) {
	return _seenIds.contains(item->fullId());
}

bool Provider::isAfter(
		not_null<const HistoryItem*> a,
		not_null<const HistoryItem*> b) {
	return (a->fullId() < b->fullId());
}

void Provider::setSearchQuery(QString query) {
	Unexpected("Media::Provider::setSearchQuery.");
}

void Provider::jumpToMessage(MsgId messageId, Fn<void(FullMsgId)>) {
	Unexpected("GlobalMedia::Provider::jumpToMessage.");
}

GlobalMediaKey Provider::sliceKey(Data::MessagePosition aroundId) const {
	return GlobalMediaKey{ aroundId };
}

void Provider::itemRemoved(not_null<const HistoryItem*> item) {
	const auto id = item->fullId();
	const auto i = _layouts.find(id);
	if (i == end(_layouts)) {
		return;
	}
	_layoutRemoved.fire(i->second.item.get());
	// The list widget handles layoutRemoved() synchronously and may
	// refresh its height from there, which can reach refreshViewer()
	// -> refreshRows() -> fillSections() -> clearStaleLayouts() before
	// we get back here, erasing this very entry, so look it up again.
	if (const auto j = _layouts.find(id); j != end(_layouts)) {
		_layouts.erase(j);
	}
}

Media::BaseLayout *Provider::getLayout(
		FullMsgId itemId,
		not_null<Overview::Layout::Delegate*> delegate) {
	auto it = _layouts.find(itemId);
	if (it == _layouts.end()) {
		if (auto layout = createLayout(itemId, delegate, _type)) {
			layout->initDimensions();
			it = _layouts.emplace(
				itemId,
				std::move(layout)).first;
		} else {
			return nullptr;
		}
	}
	it->second.stale = false;
	return it->second.item.get();
}

std::unique_ptr<Media::BaseLayout> Provider::createLayout(
		FullMsgId itemId,
		not_null<Overview::Layout::Delegate*> delegate,
		Type type) {
	const auto item = _controller->session().data().message(itemId);
	if (!item) {
		return nullptr;
	}
	switch (type) {
	case Type::Photo:
	case Type::GIF:
	case Type::Video:
	case Type::File:
	case Type::MusicFile:
	case Type::RoundVoiceFile:
	case Type::Link:
	case Type::RoundFile:
		return Media::CreateLayout(delegate, item, type, true);
	}
	Unexpected("Type in ListWidget::createLayout()");
}

Media::ListItemSelectionData Provider::computeSelectionData(
		not_null<const HistoryItem*> item,
		TextSelection selection) {
	auto result = Media::ListItemSelectionData(selection);
	result.canDelete = item->canDelete();
	result.canForward = item->allowsForward();
	return result;
}

bool Provider::allowSaveFileAs(
		not_null<const HistoryItem*> item,
		not_null<DocumentData*> document) {
	return item->allowsForward();
}

QString Provider::showInFolderPath(
		not_null<const HistoryItem*> item,
		not_null<DocumentData*> document) {
	return document->filepath(true);
}

void Provider::applyDragSelection(
		Media::ListSelectedMap &selected,
		not_null<const HistoryItem*> fromItem,
		bool skipFrom,
		not_null<const HistoryItem*> tillItem,
		bool skipTill) {
#if 0 // not used for now
	const auto fromId = GetUniversalId(fromItem) - (skipFrom ? 1 : 0);
	const auto tillId = GetUniversalId(tillItem) - (skipTill ? 0 : 1);
	for (auto i = selected.begin(); i != selected.end();) {
		const auto itemId = GetUniversalId(i->first);
		if (itemId > fromId || itemId <= tillId) {
			i = selected.erase(i);
		} else {
			++i;
		}
	}
	for (auto &layoutItem : _layouts) {
		auto &&universalId = layoutItem.first;
		if (universalId <= fromId && universalId > tillId) {
			const auto item = layoutItem.second.item->getItem();
			ChangeItemSelection(
				selected,
				item,
				computeSelectionData(item, FullSelection));
		}
	}
#endif // todo global media
}

int64 Provider::scrollTopStatePosition(not_null<HistoryItem*> item) {
	return item->position().date;
}

HistoryItem *Provider::scrollTopStateItem(Media::ListScrollTopState state) {
	const auto maybe = Data::MessagePosition{
		.date = TimeId(state.position),
	};
	if (state.item && _slice.indexOf(state.item->position())) {
		return state.item;
	} else if (const auto position = _slice.nearest(maybe)) {
		const auto id = position->fullId;
		if (const auto item = _controller->session().data().message(id)) {
			return item;
		}
	}
	return state.item;
}

void Provider::saveState(
		not_null<Media::Memento*> memento,
		Media::ListScrollTopState scrollState) {
	if (_aroundId != Data::MaxMessagePosition && scrollState.item) {
		memento->setAroundId(_aroundId.fullId);
		memento->setIdsLimit(_idsLimit);
		memento->setScrollTopItem(scrollState.item->globalId());
		memento->setScrollTopItemPosition(scrollState.position);
		memento->setScrollTopShift(scrollState.shift);
	}
}

void Provider::restoreState(
		not_null<Media::Memento*> memento,
		Fn<void(Media::ListScrollTopState)> restoreScrollState) {
	if (const auto limit = memento->idsLimit()) {
		_idsLimit = limit;
		_aroundId = { memento->aroundId() };
		restoreScrollState({
			.position = memento->scrollTopItemPosition(),
			.item = MessageByGlobalId(memento->scrollTopItem()),
			.shift = memento->scrollTopShift(),
		});
		refreshViewer();
	}
}

} // namespace Info::GlobalMedia
