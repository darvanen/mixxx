#pragma once

#include <QWidget>

#include "preferences/usersettings.h"
#include "widget/wbasewidget.h"

class AutoDJQueueDelegate;
class KeyboardEventFilter;
class Library;
class PlaylistTableModel;
class QLabel;
class QVBoxLayout;
class WTrackTableView;

/// An always-visible side panel showing the Auto DJ queue as a track table.
/// It shares the PlaylistTableModel instance owned by the AutoDJProcessor,
/// so it stays in sync with the Auto DJ view and the decks.
class WAutoDJQueue : public QWidget, public WBaseWidget {
    Q_OBJECT
  public:
    WAutoDJQueue(QWidget* pParent,
            UserSettingsPointer pConfig,
            Library* pLibrary,
            KeyboardEventFilter* pKeyboard);
    ~WAutoDJQueue() override = default;

    PlaylistTableModel* model() const {
        return m_pAutoDJTableModel;
    }
    WTrackTableView* trackTableView() const {
        return m_pTrackTableView;
    }
    /// Row of the current queue entry, -1 when nothing is selected.
    int currentQueueRow() const;

  signals:
    /// Emitted whenever the current queue entry changes. Also emitted once
    /// after every model rebuild, even if the restored row number is
    /// unchanged, so listeners reload the (possibly changed) entry.
    /// -1 means no selection.
    void currentQueueRowChanged(int row);

  private slots:
    void slotRowsAboutToBeRemoved();
    void slotRowsInserted();
    void slotRowsRemoved();

  private:
    /// Ends a model rebuild: restores the remembered current row (clamped
    /// to the new row count, falling back to row 0 so the queue is never
    /// without a current row while it has entries) and emits
    /// currentQueueRowChanged() exactly once.
    void restoreCurrentRow();
    /// Collapse the table to a single stretched title column painted by
    /// AutoDJQueueDelegate with three stacked text lines per entry. Must run
    /// after every WTrackTableView::loadTrackModel() call because that
    /// installs a fresh header and restores its saved state.
    void setupQueueColumns();
    /// Set the vertical header's default section size to the delegate's
    /// three-line row height for the table's current font.
    void applyMultiLineRowHeight();

    QVBoxLayout* m_pLayout;
    QLabel* m_pHeaderLabel;
    WTrackTableView* m_pTrackTableView;
    // Owned by the AutoDJProcessor, we do NOT take ownership.
    PlaylistTableModel* m_pAutoDJTableModel;
    // Owned by m_pTrackTableView (QObject parent).
    AutoDJQueueDelegate* m_pQueueDelegate;
    // Selection restore across model rebuilds: drag reorders, Auto DJ
    // consuming a track and other writes call select() on the shared
    // model, which removes all rows and reinserts the new result
    // (BaseSqlTableModel::clearRows() + replaceRows()), clearing the table
    // view's selection. m_selectionRestorePending doubles as suppression
    // of the transient currentRowChanged emissions during the rebuild.
    int m_rowToRestore;
    bool m_selectionRestorePending;
};
