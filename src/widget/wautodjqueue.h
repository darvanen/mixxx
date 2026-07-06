#pragma once

#include <QWidget>

#include "preferences/usersettings.h"
#include "widget/wbasewidget.h"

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
    /// after every model reset, even if the restored row number is
    /// unchanged, so listeners reload the (possibly changed) entry.
    /// -1 means no selection.
    void currentQueueRowChanged(int row);

  private slots:
    void slotModelAboutToBeReset();
    void slotModelReset();

  private:
    QVBoxLayout* m_pLayout;
    QLabel* m_pHeaderLabel;
    WTrackTableView* m_pTrackTableView;
    // Owned by the AutoDJProcessor, we do NOT take ownership.
    PlaylistTableModel* m_pAutoDJTableModel;
    // Selection restore across model resets: setTransitionTimeForRow() and
    // other writes call select() on the model, which resets it and clears
    // the table view's selection.
    int m_rowToRestore;
    bool m_inModelReset;
};
