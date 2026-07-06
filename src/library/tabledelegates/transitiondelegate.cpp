#include "library/tabledelegates/transitiondelegate.h"

#include <QDoubleSpinBox>

#include "library/playlisttablemodel.h"
#include "moc_transitiondelegate.cpp"

namespace {
// The spin box minimum is the special "Default" value that clears the
// override (revert to the global transition time). It is just below the
// lowest authorable value, so every value in [-600, 600] remains usable,
// including negative ones (gap) and zero (jump cut).
constexpr double kSpecialDefaultValue = -600.5;
constexpr double kMaxTransitionSeconds = 600.0;
} // namespace

TransitionDelegate::TransitionDelegate(QTableView* pTableView)
        : DefaultDelegate(pTableView) {
}

QWidget* TransitionDelegate::createEditor(QWidget* parent,
        const QStyleOptionViewItem& option,
        const QModelIndex& index) const {
    Q_UNUSED(option);
    Q_UNUSED(index);
    auto* pSpinBox = new QDoubleSpinBox(parent);
    pSpinBox->setDecimals(1);
    pSpinBox->setSingleStep(0.5);
    pSpinBox->setMinimum(kSpecialDefaultValue);
    pSpinBox->setMaximum(kMaxTransitionSeconds);
    pSpinBox->setSuffix(QStringLiteral(" s"));
    // The minimum means "use the global transition time".
    pSpinBox->setSpecialValueText(tr("Default"));
    return pSpinBox;
}

void TransitionDelegate::setEditorData(
        QWidget* editor, const QModelIndex& index) const {
    auto* pSpinBox = qobject_cast<QDoubleSpinBox*>(editor);
    if (!pSpinBox) {
        DefaultDelegate::setEditorData(editor, index);
        return;
    }
    bool ok = false;
    const double seconds = index.data(Qt::EditRole).toDouble(&ok);
    // No stored value shows the special "Default" text at the minimum.
    pSpinBox->setValue(ok ? seconds : pSpinBox->minimum());
}

void TransitionDelegate::setModelData(QWidget* editor,
        QAbstractItemModel* model,
        const QModelIndex& index) const {
    auto* pSpinBox = qobject_cast<QDoubleSpinBox*>(editor);
    auto* pPlaylistModel = qobject_cast<PlaylistTableModel*>(model);
    if (!pSpinBox || !pPlaylistModel) {
        DefaultDelegate::setModelData(editor, model, index);
        return;
    }
    pSpinBox->interpretText();
    const double seconds = pSpinBox->value();
    // The special value (minimum) clears the override.
    if (seconds <= pSpinBox->minimum()) {
        pPlaylistModel->setTransitionTimeForRow(index.row(), std::nullopt);
    } else {
        pPlaylistModel->setTransitionTimeForRow(index.row(), seconds);
    }
}

QString TransitionDelegate::displayText(
        const QVariant& value, const QLocale& locale) const {
    bool ok = false;
    const double seconds = value.toDouble(&ok);
    if (!ok) {
        // Entries without an override stay blank.
        return QString();
    }
    return QStringLiteral("%1 s").arg(locale.toString(seconds, 'f', 1));
}
