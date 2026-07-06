#pragma once

#include "library/tabledelegates/defaultdelegate.h"

/// Inline editor for the per-entry Auto DJ transition time column.
///
/// The value is stored in PlaylistTracks.transition_time, not on the track, so
/// the usual model edit path (setData -> setTrackValueForColumn) cannot persist
/// it -- both are sealed (final) in BaseSqlTableModel. Instead this delegate
/// commits directly to PlaylistTableModel::setTransitionTimeForRow().
class TransitionDelegate : public DefaultDelegate {
    Q_OBJECT
  public:
    explicit TransitionDelegate(QTableView* pTableView);
    ~TransitionDelegate() override = default;

    QWidget* createEditor(QWidget* parent,
            const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;
    void setEditorData(QWidget* editor, const QModelIndex& index) const override;
    void setModelData(QWidget* editor,
            QAbstractItemModel* model,
            const QModelIndex& index) const override;
    QString displayText(const QVariant& value, const QLocale& locale) const override;
};
