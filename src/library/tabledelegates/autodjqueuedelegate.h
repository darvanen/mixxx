#pragma once

#include "library/tabledelegates/tableitemdelegate.h"

class PlaylistTableModel;

/// Paints one Auto DJ queue entry as three stacked text lines inside a
/// single visible column (used by WAutoDJQueue for its narrow side panel):
///   1. "<position>. <title>" in bold
///   2. the artist
///   3. duration, BPM and the per-entry transition override, dimmed and
///      slightly smaller
/// The sibling columns feeding lines 1 and 3 stay hidden in the view; their
/// data is pulled through the model directly.
class AutoDJQueueDelegate : public TableItemDelegate {
    Q_OBJECT
  public:
    explicit AutoDJQueueDelegate(QTableView* pTableView);
    ~AutoDJQueueDelegate() override = default;

    void paintItem(QPainter* painter,
            const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;

    QSize sizeHint(const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;

    /// Height of one three-line entry for the table view's current font.
    /// WAutoDJQueue uses this to set the vertical header's default section
    /// size, since QTableView does not consult the delegate's sizeHint()
    /// unless rows are resized to contents.
    int preferredRowHeight() const;

  private:
    static int rowHeightForFont(const QFont& font);
    static QFont smallFont(const QFont& font);

    QString formatThirdLine(const QModelIndex& index) const;

    // The queue's shared Auto DJ model; may be null if the delegate is
    // (unexpectedly) installed on a different model type.
    PlaylistTableModel* m_pPlaylistModel;
    int m_positionColumn;
    int m_titleColumn;
    int m_artistColumn;
    int m_durationColumn;
    int m_bpmColumn;
};
