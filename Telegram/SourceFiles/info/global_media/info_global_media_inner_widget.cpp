/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "info/global_media/info_global_media_inner_widget.h"
#include "info/global_media/global_media_empty_state.h"
#include "ui/painter.h"
#include "ui/restricted_search_status.h"

#include "info/global_media/info_global_media_provider.h"
#include "info/global_media/info_global_media_widget.h"
#include "info/media/info_media_empty_widget.h"
#include "info/media/info_media_list_widget.h"
#include "info/info_controller.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "main/main_session_settings.h"
#include "styles/style_info.h"
#include "ui/search_field_controller.h"
#include "ui/widgets/labels.h"

namespace Info::GlobalMedia {

InnerWidget::InnerWidget(
	QWidget *parent,
	not_null<Controller*> controller)
: RpWidget(parent)
, _controller(controller)
, _empty(this) {
	_status = object_ptr<Ui::FlatLabel>(this, st::infoEmptyLabel);
	_status->hide();
	_empty->setType(type());
	_empty->heightValue(
	) | rpl::on_next(
		[this] { refreshHeight(); },
		_empty->lifetime());
	_list = setupList();
	_controller->searchQueryValue(
	) | rpl::on_next([this](const QString &query) {
		UpdateQueryEmptyState(
			*_empty,
			query,
			_list->globalMediaRestrictedSearchRetryable());
		_empty->setLoading(_list->globalMediaRestrictedSearchLoading());
	}, _list->lifetime());
	_list->heightValue() | rpl::on_next([=] {
		const auto loading = _list->globalMediaRestrictedSearchLoading();
		_empty->setLoading(loading);
		_empty->setLoadedCount(loading
			? _list->globalMediaRestrictedSearchLoadedCount()
			: std::nullopt);
		if (!_list->globalMediaRestrictedSearchRetryable()) {
			_empty->setStatus(QString(), [] {});
		}
	}, _list->lifetime());
	_list->globalMediaSearchSnapshotValue(
	) | rpl::on_next([=](
			const std::optional<GlobalMediaSliceSnapshot> &snapshot) {
		_empty->setLoading(_list->globalMediaRestrictedSearchLoading());
		if (!snapshot) {
			_restrictedSearchProgress = _list
				->globalMediaRestrictedSearchProgress();
			syncRestrictedSearchProgress();
			const auto progressText = Ui::RestrictedSearchProgressText(
				_restrictedSearchProgress);
			if (progressText.isEmpty()) {
				_status->hide();
				_empty->setStatus(QString(), [] {});
			} else {
				_status->setText(progressText);
				_status->show();
			}
			update();
			refreshHeight();
			return;
		}
		_restrictedSearchProgress = _list
			->globalMediaRestrictedSearchProgress();
		syncRestrictedSearchProgress();
		auto text = QString();
		const auto progressText = Ui::RestrictedSearchProgressText(
			_restrictedSearchProgress);
		if (snapshot->partial && !progressText.isEmpty()) {
			text = progressText;
		} else if (snapshot->partial) {
			text = _controller->session().settings().restrictedGlobalSearchEnabled()
				? Ui::RestrictedSearchFailureText(snapshot->error)
				: tr::lng_fishgram_media_search_failed(tr::now);
		} else if (!progressText.isEmpty()) {
			text = progressText;
		} else if (!snapshot->exactTotal
			&& (snapshot->hasMore
				|| _list->globalMediaRestrictedSearchLoading())) {
			text = tr::lng_search_loaded_results(
				tr::now,
				lt_count,
				snapshot->loadedCount);
		}
		_empty->setStatus(snapshot->partial
			? text
			: QString(), [=] {
				if (!_list->globalMediaRestrictedSearchCooldown()) {
					_list->retryGlobalMediaRestrictedSearch();
				}
			});
		_empty->setLoadedCount(snapshot->hasMore
			? std::make_optional(snapshot->loadedCount)
			: std::nullopt);
		if (snapshot->partial) {
			_status->setMarkedText(tr::link(text));
		} else {
			_status->setText(text);
		}
		auto filter = Ui::FlatLabel::ClickHandlerFilter();
		if (snapshot->partial) {
			filter = [=](const ClickHandlerPtr &, Qt::MouseButton) {
				if (!_list->globalMediaRestrictedSearchCooldown()) {
					_list->retryGlobalMediaRestrictedSearch();
				}
				return true;
			};
		}
		_status->setClickHandlerFilter(std::move(filter));
		_status->setCursor(snapshot->partial
			? style::cur_pointer
			: style::cur_default);
		_status->setVisible(!text.isEmpty()
			&& (!snapshot->positions.empty() || !progressText.isEmpty()));
		update();
		refreshHeight();
	}, _list->lifetime());
}

object_ptr<Media::ListWidget> InnerWidget::setupList() {
	auto result = object_ptr<Media::ListWidget>(this, _controller);

	// Setup list widget connections
	result->heightValue(
	) | rpl::on_next([this] {
		refreshHeight();
	}, result->lifetime());

	using namespace rpl::mappers;
	result->scrollToRequests(
	) | rpl::map([widget = result.data()](int to) {
		return Ui::ScrollToRequest{
			widget->y() + to,
			-1
		};
	}) | rpl::start_to_stream(
		_scrollToRequests,
		result->lifetime());

	return result;
}

Storage::SharedMediaType InnerWidget::type() const {
	return _controller->section().mediaType();
}

void InnerWidget::visibleTopBottomUpdated(
		int visibleTop,
		int visibleBottom) {
	setChildVisibleTopBottom(
		_list,
		visibleTop - _list->y(),
		visibleBottom - _list->y());
}

bool InnerWidget::showInternal(not_null<Memento*> memento) {
	if (memento->section().type() == Section::Type::GlobalMedia
		&& memento->section().mediaType() == type()) {
		restoreState(memento);
		return true;
	}
	return false;
}

void InnerWidget::saveState(not_null<Memento*> memento) {
	_list->saveState(&memento->media());
}

void InnerWidget::restoreState(not_null<Memento*> memento) {
	_list->restoreState(&memento->media());
}

rpl::producer<SelectedItems> InnerWidget::selectedListValue() const {
	return _selectedLists.events_starting_with(
		_list->selectedListValue()
	) | rpl::flatten_latest();
}

void InnerWidget::selectionAction(SelectionAction action) {
	_list->selectionAction(action);
}

InnerWidget::~InnerWidget() = default;

int InnerWidget::resizeGetHeight(int newWidth) {
	_inResize = true;
	auto guard = gsl::finally([this] { _inResize = false; });

	_status->resizeToNaturalWidth(
		newWidth - 2 * st::infoEmptyLabelSkip);
	_list->resizeToWidth(newWidth);
	_empty->resizeToWidth(newWidth);
	return recountHeight();
}

void InnerWidget::refreshHeight() {
	if (_inResize) {
		return;
	}
	resize(width(), recountHeight());
}

bool InnerWidget::restrictedSearchProgressSlides() const {
	const auto &progress = _restrictedSearchProgress;
	return progress.phase == RestrictedSearch::ProgressPhase::Indeterminate
		|| (progress.phase == RestrictedSearch::ProgressPhase::Blocked
			&& progress.total <= 0);
}

void InnerWidget::syncRestrictedSearchProgress() {
	if (!_restrictedSearchProgressAnimationReady) {
		_restrictedSearchProgressAnimation.init([=](crl::time) {
			if (!restrictedSearchProgressSlides()) {
				return false;
			}
			update();
			return true;
		});
		_restrictedSearchProgressAnimationReady = true;
	}
	if (restrictedSearchProgressSlides()
		&& !_restrictedSearchProgressAnimation.animating()) {
		_restrictedSearchProgressAnimation.start();
	}
}

void InnerWidget::paintEvent(QPaintEvent *e) {
	RpWidget::paintEvent(e);
	if (!_restrictedSearchProgress.barVisible() || width() <= 0) {
		return;
	}
	auto p = Painter(this);
	const auto line = st::infoRestrictedSearchProgress;
	const auto top = (_status && _status->isVisible())
		? std::max(0, _status->y() + _status->height() - line)
		: 0;
	const auto fullWidth = width();
	const auto &progress = _restrictedSearchProgress;
	const auto known = progress.total > 0
		&& (progress.phase == RestrictedSearch::ProgressPhase::Determinate
			|| progress.phase == RestrictedSearch::ProgressPhase::Blocked);
	if (known) {
		auto filled = fullWidth * progress.completed / progress.total;
		if (filled < 0) {
			filled = 0;
		} else if (filled > fullWidth) {
			filled = fullWidth;
		}
		if (filled > 0) {
			p.fillRect(0, top, filled, line, st::windowActiveTextFg);
		}
		return;
	}
	const auto span = std::max(line, fullWidth / 4);
	const auto travel = std::max(1, fullWidth + span);
	constexpr auto kPeriod = crl::time(1200);
	const auto shift = int((crl::now() % kPeriod) * travel / kPeriod) - span;
	const auto left = std::max(0, shift);
	const auto right = std::min(fullWidth, shift + span);
	if (right > left) {
		p.fillRect(left, top, right - left, line, st::windowActiveTextFg);
	}
}

int InnerWidget::recountHeight() {
	auto top = 0;
	auto listHeight = 0;
	if (_status && _status->isVisible()) {
		_status->moveToLeft(st::infoEmptyLabelSkip, top, width());
		top += _status->height();
	}
	if (_list) {
		_list->moveToLeft(0, top);
		listHeight = _list->heightNoMargins();
		top += listHeight;
	}
	if (listHeight > 0) {
		_empty->hide();
	} else {
		_empty->show();
		_empty->moveToLeft(0, top);
		top += _empty->heightNoMargins();
	}
	return top;
}

void InnerWidget::setScrollHeightValue(rpl::producer<int> value) {
	using namespace rpl::mappers;
	_empty->setFullHeight(rpl::combine(
		std::move(value),
		_listTops.events_starting_with(
			_list->topValue()
		) | rpl::flatten_latest(),
		_1 - _2));
}

rpl::producer<Ui::ScrollToRequest> InnerWidget::scrollToRequests() const {
	return _scrollToRequests.events();
}

} // namespace Info::GlobalMedia
