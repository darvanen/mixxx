#include "library/tabledelegates/autodjqueuedelegate.h"

#include <QFontMetrics>
#include <QPainter>
#include <QTableView>
#include <optional>

#include "library/columncache.h"
#include "library/playlisttablemodel.h"
#include "moc_autodjqueuedelegate.cpp"
#include "util/assert.h"

namespace {

// Scale factor for the dimmed, smaller third line.
constexpr qreal kSmallFontScale = 0.85;
constexpr qreal kDimmedTextOpacity = 0.6;
// Separator between the duration/BPM/transition parts of the third line.
const QString kPartSeparator = QStringLiteral(" · ");

QColor textColorForOption(
        const QStyleOptionViewItem& option, const QModelIndex& index) {
    const QPalette::ColorGroup colorGroup = (option.state & QStyle::State_Enabled)
            ? ((option.state & QStyle::State_Active)
                              ? QPalette::Normal
                              : QPalette::Inactive)
            : QPalette::Disabled;
    if (option.state & QStyle::State_Selected) {
        // TableItemDelegate::paint() has already blended the model's
        // foreground color (played/missing) into HighlightedText.
        return option.palette.color(colorGroup, QPalette::HighlightedText);
    }
    // Honor the 'played'/'missing' color provided by the model.
    const QVariant foreground = index.data(Qt::ForegroundRole);
    if (foreground.canConvert<QBrush>()) {
        const QBrush brush = qvariant_cast<QBrush>(foreground);
        if (brush.style() != Qt::NoBrush) {
            return brush.color();
        }
    }
    return option.palette.color(colorGroup, QPalette::Text);
}

} // anonymous namespace

AutoDJQueueDelegate::AutoDJQueueDelegate(QTableView* pTableView)
        : TableItemDelegate(pTableView),
          m_pPlaylistModel(qobject_cast<PlaylistTableModel*>(pTableView->model())),
          m_positionColumn(-1),
          m_titleColumn(-1),
          m_artistColumn(-1),
          m_durationColumn(-1),
          m_bpmColumn(-1) {
    DEBUG_ASSERT(m_pPlaylistModel);
    if (m_pPlaylistModel) {
        m_positionColumn = m_pPlaylistModel->fieldIndex(
                ColumnCache::COLUMN_PLAYLISTTRACKSTABLE_POSITION);
        m_titleColumn = m_pPlaylistModel->fieldIndex(
                ColumnCache::COLUMN_LIBRARYTABLE_TITLE);
        m_artistColumn = m_pPlaylistModel->fieldIndex(
                ColumnCache::COLUMN_LIBRARYTABLE_ARTIST);
        m_durationColumn = m_pPlaylistModel->fieldIndex(
                ColumnCache::COLUMN_LIBRARYTABLE_DURATION);
        m_bpmColumn = m_pPlaylistModel->fieldIndex(
                ColumnCache::COLUMN_LIBRARYTABLE_BPM);
    }
}

// static
QFont AutoDJQueueDelegate::smallFont(const QFont& font) {
    QFont small(font);
    if (small.pointSizeF() > 0) {
        small.setPointSizeF(qMax(6.0, small.pointSizeF() * kSmallFontScale));
    } else if (small.pixelSize() > 0) {
        small.setPixelSize(qMax(8,
                static_cast<int>(small.pixelSize() * kSmallFontScale)));
    }
    return small;
}

// static
int AutoDJQueueDelegate::rowHeightForFont(const QFont& font) {
    QFont boldFont(font);
    boldFont.setBold(true);
    const QFontMetrics boldMetrics(boldFont);
    const QFontMetrics normalMetrics(font);
    const QFontMetrics smallMetrics(smallFont(font));
    // Three text lines plus vertical padding derived from the font size.
    const int padding = normalMetrics.height() / 3;
    return boldMetrics.lineSpacing() +
            normalMetrics.lineSpacing() +
            smallMetrics.lineSpacing() +
            padding;
}

int AutoDJQueueDelegate::preferredRowHeight() const {
    return rowHeightForFont(m_pTableView->font());
}

QSize AutoDJQueueDelegate::sizeHint(
        const QStyleOptionViewItem& option, const QModelIndex& index) const {
    QSize size = QStyledItemDelegate::sizeHint(option, index);
    size.setHeight(rowHeightForFont(option.font));
    return size;
}

QString AutoDJQueueDelegate::formatThirdLine(const QModelIndex& index) const {
    QStringList parts;
    const int row = index.row();
    if (m_durationColumn >= 0) {
        // Already formatted as m:ss by BaseTrackTableModel.
        const QString duration = index.siblingAtColumn(m_durationColumn)
                                         .data(Qt::DisplayRole)
                                         .toString();
        if (!duration.isEmpty()) {
            parts.append(duration);
        }
    }
    if (m_bpmColumn >= 0) {
        // The edit role yields the raw BPM value, 0.0 when undefined.
        const double bpm = index.siblingAtColumn(m_bpmColumn)
                                   .data(Qt::EditRole)
                                   .toDouble();
        if (bpm > 0) {
            parts.append(QStringLiteral("%1 BPM").arg(
                    QString::number(bpm, 'f', 1)));
        }
    }
    if (m_pPlaylistModel) {
        const std::optional<double> transitionTime =
                m_pPlaylistModel->getTransitionTimeForRow(row);
        if (transitionTime) {
            QString transition = QStringLiteral("%1 s").arg(
                    QString::number(*transitionTime, 'f', 1));
            if (*transitionTime < 0) {
                transition += QStringLiteral(" (gap)");
            }
            parts.append(transition);
        }
    }
    return parts.join(kPartSeparator);
}

void AutoDJQueueDelegate::paintItem(QPainter* painter,
        const QStyleOptionViewItem& option,
        const QModelIndex& index) const {
    if (!m_pPlaylistModel || m_titleColumn < 0) {
        // Not the expected model, fall back to plain single-line painting.
        TableItemDelegate::paintItem(painter, option, index);
        return;
    }

    // Line 1: "<position>. <title>" in bold.
    const QString title = index.siblingAtColumn(m_titleColumn)
                                  .data(Qt::DisplayRole)
                                  .toString();
    QString firstLine = title;
    if (m_positionColumn >= 0) {
        const QString position = index.siblingAtColumn(m_positionColumn)
                                         .data(Qt::DisplayRole)
                                         .toString();
        if (!position.isEmpty()) {
            firstLine = QStringLiteral("%1. %2").arg(position, title);
        }
    }
    // Line 2: the artist.
    const QString secondLine = m_artistColumn >= 0
            ? index.siblingAtColumn(m_artistColumn)
                      .data(Qt::DisplayRole)
                      .toString()
            : QString();
    // Line 3: duration, BPM and transition override, dimmed.
    const QString thirdLine = formatThirdLine(index);

    QFont boldFont(option.font);
    boldFont.setBold(true);
    const QFont dimmedFont = smallFont(option.font);
    const QFontMetrics boldMetrics(boldFont);
    const QFontMetrics normalMetrics(option.font);
    const QFontMetrics smallMetrics(dimmedFont);

    const QColor textColor = textColorForOption(option, index);
    QColor dimmedColor(textColor);
    dimmedColor.setAlphaF(
            static_cast<qreal>(textColor.alphaF()) * kDimmedTextOpacity);

    const int hMargin = qMax(2, normalMetrics.averageCharWidth() / 2);
    const int contentHeight = boldMetrics.lineSpacing() +
            normalMetrics.lineSpacing() +
            smallMetrics.lineSpacing();
    const QRect contentRect = option.rect.adjusted(hMargin, 0, -hMargin, 0);
    const int width = contentRect.width();
    // Center the three lines vertically inside the (padded) row.
    int y = contentRect.top() +
            qMax(0, (contentRect.height() - contentHeight) / 2);

    painter->setFont(boldFont);
    painter->setPen(textColor);
    painter->drawText(
            QRect(contentRect.left(), y, width, boldMetrics.lineSpacing()),
            Qt::AlignLeft | Qt::AlignVCenter,
            boldMetrics.elidedText(firstLine, Qt::ElideRight, width));
    y += boldMetrics.lineSpacing();

    painter->setFont(option.font);
    painter->drawText(
            QRect(contentRect.left(), y, width, normalMetrics.lineSpacing()),
            Qt::AlignLeft | Qt::AlignVCenter,
            normalMetrics.elidedText(secondLine, Qt::ElideRight, width));
    y += normalMetrics.lineSpacing();

    painter->setFont(dimmedFont);
    painter->setPen(dimmedColor);
    painter->drawText(
            QRect(contentRect.left(), y, width, smallMetrics.lineSpacing()),
            Qt::AlignLeft | Qt::AlignVCenter,
            smallMetrics.elidedText(thirdLine, Qt::ElideRight, width));

    if (option.state & QStyle::State_HasFocus) {
        drawBorder(painter, m_focusBorderColor, option.rect);
    }
}
