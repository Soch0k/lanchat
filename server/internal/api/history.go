package api

import (
	"context"
	"time"

	"lanchat/server/internal/chat"
)

// RunHistoryPrune executes the yearly text-history job using the application
// clock. It is exported so tests can drive the job deterministically.
func (a *App) RunHistoryPrune(ctx context.Context) (chat.HistoryPruneResult, error) {
	return a.chats.PruneHistory(ctx, a.now(), a.cfg.Location)
}

// startHistoryPrune starts the 1 January 00:00 scheduler and the startup
// catch-up. The stored settings.history_pruned_year makes both paths
// idempotent.
func (a *App) startHistoryPrune(ctx context.Context) {
	if !a.historyStarted.CompareAndSwap(false, true) {
		return
	}
	a.bgWG.Add(1)
	go func() {
		defer a.bgWG.Done()
		a.historyPruneLoop(ctx)
	}()
}

func (a *App) historyPruneLoop(ctx context.Context) {
	a.runHistoryPruneOnce(ctx, "startup")

	for {
		now := a.now()
		next := nextHistoryPruneAt(now, a.cfg.Location)
		wait := next.Sub(now)
		if wait <= 0 {
			// Defensive: never spin if the clock jumps back or is frozen.
			wait = time.Second
		}
		timer := time.NewTimer(wait)
		select {
		case <-ctx.Done():
			if !timer.Stop() {
				select {
				case <-timer.C:
				default:
				}
			}
			return
		case <-timer.C:
			// Guard against a timer firing marginally early around the
			// boundary; recompute instead of skipping the new year.
			if a.now().Before(next) {
				continue
			}
			a.runHistoryPruneOnce(ctx, "scheduled")
		}
	}
}

func (a *App) runHistoryPruneOnce(ctx context.Context, trigger string) {
	result, err := a.RunHistoryPrune(ctx)
	if err != nil {
		a.logger.Warn("history prune failed", "trigger", trigger, "error", err)
		return
	}
	if result.Skipped {
		return
	}
	for _, detail := range result.Details {
		a.logger.Info("history.pruned",
			"trigger", trigger,
			"year", result.Year,
			"chat_id", detail.ChatID,
			"count", detail.DeletedMessages,
		)
	}
	a.logger.Info("history prune completed",
		"trigger", trigger,
		"year", result.Year,
		"chats", result.Chats,
		"deleted_messages", result.DeletedMessages,
	)
}

// nextHistoryPruneAt is the next 1 January 00:00 in the server timezone.
func nextHistoryPruneAt(now time.Time, location *time.Location) time.Time {
	if location == nil {
		location = time.Local
	}
	local := now.In(location)
	return time.Date(local.Year()+1, time.January, 1, 0, 0, 0, 0, location)
}
