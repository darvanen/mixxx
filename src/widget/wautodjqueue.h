#pragma once

#include <QWidget>

#include "preferences/usersettings.h"
#include "util/parented_ptr.h"
#include "widget/wbasewidget.h"

class AutoDJQueueDelegate;
class ControlProxy;
class KeyboardEventFilter;
class Library;
class PlaylistTableModel;
class QLabel;
class QStackedWidget;
class QTabBar;
class QVBoxLayout;
class WTrackTableView;

/// An always-visible side panel with two tabs: the Auto DJ queue and the
/// Shortlist. The queue tab shares the PlaylistTableModel instance owned by
/// the AutoDJProcessor, so it stays in sync with the Auto DJ view and the
/// decks. The Shortlist tab shows the persistent Shortlist model owned by the
/// Library. The active tab is published on [Shortlist],active_tab so the
/// library-table double-click can target it; the whole panel's visibility is
/// bound to [Shortlist],show_panel, which is forced on (and cannot be turned
/// off) while Auto DJ is enabled.
class WAutoDJQueue : public QWidget, public WBaseWidget {
    Q_OBJECT
  public:
    WAutoDJQueue(QWidget* pParent,
            UserSettingsPointer pConfig,
            Library* pLibrary,
            KeyboardEventFilter* pKeyboard);
    // Defined in the .cpp so the forward-declared ControlProxy members are
    // complete where they are destroyed.
    ~WAutoDJQueue() override;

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
    /// User switched tabs: show the matching page and publish the index on
    /// [Shortlist],active_tab.
    void slotTabChanged(int index);
    /// Auto DJ was enabled/disabled: force the panel visible while enabled.
    void slotAutoDJEnabledChanged(double value);
    /// The panel-visibility control changed: while Auto DJ is enabled, snap
    /// any attempt to hide the panel back to visible.
    void slotShowPanelChanged(double value);

  private:
    /// Ends a model rebuild: restores the remembered current row (clamped
    /// to the new row count, falling back to row 0 so the queue is never
    /// without a current row while it has entries) and emits
    /// currentQueueRowChanged() exactly once.
    void restoreCurrentRow();
    /// Collapse a track table to a single stretched title column painted by
    /// AutoDJQueueDelegate with three stacked text lines per entry. Must run
    /// after every WTrackTableView::loadTrackModel() call because that
    /// installs a fresh header and restores its saved state. Returns the
    /// delegate it installed so the caller can size rows to it.
    AutoDJQueueDelegate* setupQueueColumns(
            WTrackTableView* pView, PlaylistTableModel* pModel);
    /// Set a view's vertical header default section size to the delegate's
    /// three-line row height for the table's current font.
    void applyMultiLineRowHeight(WTrackTableView* pView, AutoDJQueueDelegate* pDelegate);

    QVBoxLayout* m_pLayout;
    QTabBar* m_pTabBar;
    QStackedWidget* m_pStack;

    // Queue tab.
    WTrackTableView* m_pTrackTableView;
    // Owned by the AutoDJProcessor, we do NOT take ownership.
    PlaylistTableModel* m_pAutoDJTableModel;
    // Owned by m_pTrackTableView (QObject parent).
    AutoDJQueueDelegate* m_pQueueDelegate;

    // Shortlist tab.
    WTrackTableView* m_pShortlistTableView;
    // Owned by the Library, we do NOT take ownership.
    PlaylistTableModel* m_pShortlistTableModel;
    // Owned by m_pShortlistTableView (QObject parent).
    AutoDJQueueDelegate* m_pShortlistDelegate;

    // Panel controls (the ControlObjects are owned by the Library).
    parented_ptr<ControlProxy> m_pActiveTabControl;
    parented_ptr<ControlProxy> m_pShowPanelControl;
    parented_ptr<ControlProxy> m_pAutoDJEnabledControl;

    // Selection restore across model rebuilds: drag reorders, Auto DJ
    // consuming a track and other writes call select() on the shared
    // model, which removes all rows and reinserts the new result
    // (BaseSqlTableModel::clearRows() + replaceRows()), clearing the table
    // view's selection. m_selectionRestorePending doubles as suppression
    // of the transient currentRowChanged emissions during the rebuild.
    int m_rowToRestore;
    bool m_selectionRestorePending;
};
