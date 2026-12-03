#include "api/restricted_search_progress.h"
#include "dialogs/restricted_search_pending.h"

#include <cassert>

int main() {
	auto pending = Dialogs::RestrictedSearchPending();

	// Finishing native search does not touch this independent state.
	pending.begin(1);
	assert(pending.pending());
	assert(pending.finishPage(1));
	assert(!pending.pending());

	// A completed incomplete search is not a successful empty result.
	assert(pending.emptyState(true) == Dialogs::RestrictedSearchEmptyState::Incomplete);
	assert(pending.emptyState(false) == Dialogs::RestrictedSearchEmptyState::Complete);
	pending.begin(6);
	assert(pending.emptyState(true) == Dialogs::RestrictedSearchEmptyState::Pending);
	assert(!pending.finishPage(5));
	assert(pending.emptyState(true) == Dialogs::RestrictedSearchEmptyState::Pending);
	assert(pending.finishPage(6));
	assert(pending.emptyState(true) == Dialogs::RestrictedSearchEmptyState::Incomplete);

	// Cancelling a query invalidates late pages, including after a new query.
	pending.begin(2);
	pending.cancel(3);
	pending.begin(4);
	assert(!pending.finishPage(2));
	assert(pending.pending());
	assert(pending.finishPage(4));
	assert(!pending.pending());

	// Retry keeps the same generation pending until its replacement page lands.
	pending.begin(5);
	pending.begin(5);
	assert(pending.pending());
	assert(pending.finishPage(5));
	assert(!pending.pending());

	pending.begin(7);
	assert(pending.current(7));
	assert(!pending.current(6));
	assert(!pending.current(0));
	pending.cancel(8);
	assert(pending.current(8));
	assert(!pending.pending());
	assert(!pending.finishPage(7));

	const auto merged = RestrictedSearch::MergePreviewKeys(
		{ { 100, 1, 1 }, { 80, 1, 2 } },
		{ { 100, 1, 1 }, { 120, 2, 5 }, { 90, 3, 1 } });
	assert(merged.size() == 4);
	assert((merged[0] == RestrictedSearch::PreviewKey{ 120, 2, 5 }));
	assert((merged[1] == RestrictedSearch::PreviewKey{ 100, 1, 1 }));
	assert((merged[2] == RestrictedSearch::PreviewKey{ 90, 3, 1 }));
	assert((merged[3] == RestrictedSearch::PreviewKey{ 80, 1, 2 }));

	auto blocked = RestrictedSearch::Progress();
	blocked.phase = RestrictedSearch::ProgressPhase::Blocked;
	blocked.completed = 1;
	blocked.total = 4;
	blocked.block = RestrictedSearch::ProgressBlock::FloodWait;
	assert(blocked.barVisible());
	assert(blocked.percent() == 25);
	auto unknown = RestrictedSearch::Progress();
	unknown.phase = RestrictedSearch::ProgressPhase::Indeterminate;
	assert(unknown.barVisible());
	assert(unknown.percent() == -1);
	assert(!RestrictedSearch::Progress().barVisible());
}
