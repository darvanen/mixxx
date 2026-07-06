#include "widget/wautodjqueue.h"

#include <QItemSelectionModel>
#include <QLabel>
#include <QVBoxLayout>
#include <QtDebug>
#include <algorithm>

#include "controllers/keyboard/keyboardeventfilter.h"
#include "library/library.h"
#include "library/playlisttablemodel.h"
#include "moc_wautodjqueue.cpp"
#include "widget/wlibrary.h"
#include "widget/wtracktableview.h"

WAutoDJQueue::WAutoDJQueue(QWidget* pParent,
        UserSettingsPointer pConfig,
        Library* pLibrary,
        KeyboardEventFilter* pKeyboard)
        : QWidget(pParent),
          WBaseWidget(this),
          m_pLayout(new QVBoxLayout(this)),
          m_pHeaderLabel(new QLabel(tr("Auto DJ Queue"), this)),
          m_pTrackTableView(new WTrackTableView(this,
                  pConfig,
                  pLibrary,
                  WLibrary::kDefaultTrackTableBackgroundColorOpacity)),
          m_pAutoDJTableModel(nullptr),
          m_rowToRestore(-1),
          m_inModelReset(false) {
    // Hardcoded so the header is readable on the dark skin backgrounds;
    // proper skin theming comes later.
    m_pHeaderLabel->setStyleSheet(QStringLiteral(
            "QLabel { color: #aaa; font-weight: bold; font-size: 14px;"
            " padding: 3px 4px; }"));

    m_pLayout->setContentsMargins(0, 0, 0, 0);
    m_pLayout->setSpacing(0);
    m_pLayout->addWidget(m_pHeaderLabel);
    m_pLayout->addWidget(m_pTrackTableView, 1);

    m_pTrackTableView->installEventFilter(pKeyboard);

    connect(m_pTrackTableView,
            &WTrackTableView::loadTrack,
            pLibrary,
            &Library::slotLoadTrack);
    connect(m_pTrackTableView,
            &WTrackTableView::loadTrackToPlayer,
            pLibrary,
            &Library::slotLoadTrackToPlayer);

    connect(pLibrary,
            &Library::setTrackTableFont,
            m_pTrackTableView,
            &WTrackTableView::setTrackTableFont);
    connect(pLibrary,
            &Library::setTrackTableRowHeight,
            m_pTrackTableView,
            &WTrackTableView::setTrackTableRowHeight);
    connect(pLibrary,
            &Library::setSelectedClick,
            m_pTrackTableView,
            &WTrackTableView::setSelectedClick);

    // Apply the current library settings. The corresponding Library signals
    // may have been emitted before this widget was created while parsing
    // the skin.
    m_pTrackTableView->setTrackTableFont(pLibrary->getTrackTableFont());
    m_pTrackTableView->setTrackTableRowHeight(pLibrary->getTrackTableRowHeight());
    m_pTrackTableView->setSelectedClick(pLibrary->selectedClickEnabled());

    // A distinct drag-and-drop identifier: drops whose source identifier
    // matches the receiver's own are rejected as self-drops, so keeping the
    // default "library" here would block drags from the main library table.
    m_pTrackTableView->setSourceIdentifier(QStringLiteral("autodjqueue"));

    // We do _NOT_ take ownership of this from AutoDJProcessor.
    m_pAutoDJTableModel = pLibrary->autoDJTableModel();
    if (m_pAutoDJTableModel) {
        m_pTrackTableView->loadTrackModel(m_pAutoDJTableModel);
        QItemSelectionModel* pSelectionModel = m_pTrackTableView->selectionModel();
        if (pSelectionModel) {
            connect(pSelectionModel,
                    &QItemSelectionModel::currentRowChanged,
                    this,
                    [this](const QModelIndex& current, const QModelIndex&) {
                        if (m_inModelReset) {
                            // Transient changes during a model reset are
                            // handled by slotModelReset(), which emits once
                            // at the end.
                            return;
                        }
                        emit currentQueueRowChanged(
                                current.isValid() ? current.row() : -1);
                    });
        }
        connect(m_pAutoDJTableModel,
                &QAbstractItemModel::modelAboutToBeReset,
                this,
                &WAutoDJQueue::slotModelAboutToBeReset);
        connect(m_pAutoDJTableModel,
                &QAbstractItemModel::modelReset,
                this,
                &WAutoDJQueue::slotModelReset);
        // Never-empty selection: the transition editor mirrors the current
        // queue entry, so make one current right away if the queue already
        // has rows.
        if (pSelectionModel && m_pAutoDJTableModel->rowCount() > 0 &&
                !m_pTrackTableView->currentIndex().isValid()) {
            pSelectionModel->setCurrentIndex(
                    m_pAutoDJTableModel->index(0, 0),
                    QItemSelectionModel::ClearAndSelect |
                            QItemSelectionModel::Rows);
        }
    } else {
        qWarning() << "WAutoDJQueue: Auto DJ table model is not available,"
                   << "the queue panel will remain empty";
    }
}

int WAutoDJQueue::currentQueueRow() const {
    const QModelIndex current = m_pTrackTableView->currentIndex();
    return current.isValid() ? current.row() : -1;
}

void WAutoDJQueue::slotModelAboutToBeReset() {
    m_rowToRestore = currentQueueRow();
    m_inModelReset = true;
}

void WAutoDJQueue::slotModelReset() {
    m_inModelReset = false;
    if (!m_pAutoDJTableModel) {
        return;
    }
    int row = currentQueueRow();
    QItemSelectionModel* pSelectionModel = m_pTrackTableView->selectionModel();
    if (row < 0 && pSelectionModel) {
        // The reset cleared the selection; restore the previously current
        // row (clamped to the new row count). Never leave the queue without
        // a current row while it has entries: without a remembered row fall
        // back to the first one.
        const int rowCount = m_pAutoDJTableModel->rowCount();
        if (rowCount > 0) {
            row = m_rowToRestore >= 0
                    ? std::min(m_rowToRestore, rowCount - 1)
                    : 0;
            // Suppress the emission from setCurrentIndex(); we emit exactly
            // once below.
            m_inModelReset = true;
            pSelectionModel->setCurrentIndex(
                    m_pAutoDJTableModel->index(row, 0),
                    QItemSelectionModel::ClearAndSelect |
                            QItemSelectionModel::Rows);
            m_inModelReset = false;
        }
    }
    m_rowToRestore = -1;
    // Emitted even if the row number did not change: the model contents
    // may have, so listeners need to reload the entry.
    emit currentQueueRowChanged(row);
}
