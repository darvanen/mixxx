#include "widget/wautodjqueue.h"

#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QVBoxLayout>
#include <QtDebug>
#include <algorithm>

#include "controllers/keyboard/keyboardeventfilter.h"
#include "library/columncache.h"
#include "library/library.h"
#include "library/playlisttablemodel.h"
#include "library/tabledelegates/autodjqueuedelegate.h"
#include "moc_wautodjqueue.cpp"
#include "util/assert.h"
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
          m_pQueueDelegate(nullptr),
          m_rowToRestore(-1),
          m_selectionRestorePending(false) {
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

    // Row heights are derived from the delegate's three-line layout in
    // applyMultiLineRowHeight(). Library::setTrackTableRowHeight is
    // deliberately NOT connected here: it would shrink the rows back to the
    // single-line height configured for the regular library tables. A font
    // change alters the required three-line height, so re-apply it after
    // every font update.
    connect(pLibrary,
            &Library::setTrackTableFont,
            this,
            [this](const QFont& font) {
                m_pTrackTableView->setTrackTableFont(font);
                applyMultiLineRowHeight();
            });
    connect(pLibrary,
            &Library::setSelectedClick,
            m_pTrackTableView,
            &WTrackTableView::setSelectedClick);

    // Apply the current library settings. The corresponding Library signals
    // may have been emitted before this widget was created while parsing
    // the skin.
    m_pTrackTableView->setTrackTableFont(pLibrary->getTrackTableFont());
    m_pTrackTableView->setSelectedClick(pLibrary->selectedClickEnabled());

    // A distinct drag-and-drop identifier: drops whose source identifier
    // matches the receiver's own are rejected as self-drops, so keeping the
    // default "library" here would block drags from the main library table.
    m_pTrackTableView->setSourceIdentifier(QStringLiteral("autodjqueue"));

    // We do _NOT_ take ownership of this from AutoDJProcessor.
    m_pAutoDJTableModel = pLibrary->autoDJTableModel();
    if (m_pAutoDJTableModel) {
        m_pTrackTableView->loadTrackModel(m_pAutoDJTableModel);
        setupQueueColumns();
        QItemSelectionModel* pSelectionModel = m_pTrackTableView->selectionModel();
        if (pSelectionModel) {
            connect(pSelectionModel,
                    &QItemSelectionModel::currentRowChanged,
                    this,
                    [this](const QModelIndex& current, const QModelIndex&) {
                        if (m_selectionRestorePending) {
                            // Transient changes during a model rebuild are
                            // handled by restoreCurrentRow(), which emits
                            // once at the end.
                            return;
                        }
                        emit currentQueueRowChanged(
                                current.isValid() ? current.row() : -1);
                    });
        }
        // The shared model is rebuilt through select() (all rows removed,
        // then the new result inserted), which drops the view's current
        // row. Note: BaseSqlTableModel never emits modelReset, so the
        // rebuild has to be tracked through the row signals.
        connect(m_pAutoDJTableModel,
                &QAbstractItemModel::rowsAboutToBeRemoved,
                this,
                &WAutoDJQueue::slotRowsAboutToBeRemoved);
        connect(m_pAutoDJTableModel,
                &QAbstractItemModel::rowsInserted,
                this,
                &WAutoDJQueue::slotRowsInserted);
        connect(m_pAutoDJTableModel,
                &QAbstractItemModel::rowsRemoved,
                this,
                &WAutoDJQueue::slotRowsRemoved);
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

void WAutoDJQueue::setupQueueColumns() {
    // loadTrackModel() installed a WTrackTableViewHeader that persists its
    // state as a model setting ("header_state_pb") shared with the regular
    // Auto DJ table view (same PlaylistTableModel instance). Replace it with
    // a plain QHeaderView so the queue's single-column layout is neither
    // saved on shutdown (which would hide almost every column in the Auto DJ
    // view on the next start) nor clobbered by that view's saved state.
    // A plain header also never gets saveHeaderState() called on it, because
    // WTrackTableView only saves headers that cast to WTrackTableViewHeader.
    auto* pHeader = new QHeaderView(Qt::Horizontal, m_pTrackTableView);
    m_pTrackTableView->setHorizontalHeader(pHeader);
    pHeader->hide();

    const int titleColumn = m_pAutoDJTableModel->fieldIndex(
            ColumnCache::COLUMN_LIBRARYTABLE_TITLE);
    VERIFY_OR_DEBUG_ASSERT(titleColumn >= 0) {
        return;
    }
    // Hide everything except the title column; the delegate pulls position,
    // artist, duration, BPM and transition data from the model directly, so
    // those columns do not need to be visible.
    const int columnCount = m_pAutoDJTableModel->columnCount();
    for (int i = 0; i < columnCount; ++i) {
        pHeader->setSectionHidden(i, i != titleColumn);
    }
    // The single visible column fills the entire viewport width.
    pHeader->setSectionResizeMode(titleColumn, QHeaderView::Stretch);

    // Paint each entry as three stacked text lines. The delegate replaces
    // whatever delegateForColumn() assigned to the title column (none, as of
    // today). The view does not own delegates, so delete the old one like
    // WTrackTableView::loadTrackModel() does.
    auto* pQueueDelegate = new AutoDJQueueDelegate(m_pTrackTableView);
    QAbstractItemDelegate* pOldDelegate =
            m_pTrackTableView->itemDelegateForColumn(titleColumn);
    m_pTrackTableView->setItemDelegateForColumn(titleColumn, pQueueDelegate);
    delete pOldDelegate;
    m_pQueueDelegate = pQueueDelegate;

    applyMultiLineRowHeight();
}

void WAutoDJQueue::applyMultiLineRowHeight() {
    if (!m_pQueueDelegate) {
        // A font change can arrive before the model (and thus the delegate)
        // is available.
        return;
    }
    m_pTrackTableView->verticalHeader()->setDefaultSectionSize(
            m_pQueueDelegate->preferredRowHeight());
}

int WAutoDJQueue::currentQueueRow() const {
    const QModelIndex current = m_pTrackTableView->currentIndex();
    return current.isValid() ? current.row() : -1;
}

void WAutoDJQueue::slotRowsAboutToBeRemoved() {
    if (m_selectionRestorePending) {
        return;
    }
    // A removal starts a rebuild (select() removes all rows before it
    // reinserts the new result): remember the current row and suppress the
    // transient currentRowChanged emissions until the rebuild is over.
    m_rowToRestore = currentQueueRow();
    m_selectionRestorePending = true;
}

void WAutoDJQueue::slotRowsInserted() {
    if (!m_selectionRestorePending) {
        // Rows appeared without a preceding removal: the queue went from
        // empty to non-empty. Enforce the never-empty selection invariant
        // through the same restore path (no remembered row, so it falls
        // back to row 0).
        m_rowToRestore = -1;
        m_selectionRestorePending = true;
    }
    // The rebuild's reinsertion has happened; restore now, after the
    // insertion, never between the removal and the insertion.
    restoreCurrentRow();
}

void WAutoDJQueue::slotRowsRemoved() {
    if (!m_selectionRestorePending) {
        return;
    }
    // Within a clearRows()+replaceRows() rebuild the matching insertion
    // has not fired yet, but a select() with an empty result ends with
    // this removal. Defer the decision until the rebuild (which runs
    // synchronously) has finished; if slotRowsInserted() has restored the
    // selection by then, the deferred call is a no-op.
    QMetaObject::invokeMethod(this,
            &WAutoDJQueue::restoreCurrentRow,
            Qt::QueuedConnection);
}

void WAutoDJQueue::restoreCurrentRow() {
    if (!m_selectionRestorePending) {
        // Already restored by the rowsInserted of the same rebuild.
        return;
    }
    if (!m_pAutoDJTableModel) {
        m_selectionRestorePending = false;
        return;
    }
    int row = currentQueueRow();
    QItemSelectionModel* pSelectionModel = m_pTrackTableView->selectionModel();
    if (row < 0 && pSelectionModel) {
        // The rebuild cleared the selection; restore the previously current
        // row (clamped to the new row count). Never leave the queue without
        // a current row while it has entries: without a remembered row fall
        // back to the first one.
        const int rowCount = m_pAutoDJTableModel->rowCount();
        if (rowCount > 0) {
            row = m_rowToRestore >= 0
                    ? std::min(m_rowToRestore, rowCount - 1)
                    : 0;
            // m_selectionRestorePending is still set, so the emission from
            // setCurrentIndex() stays suppressed; we emit exactly once
            // below.
            pSelectionModel->setCurrentIndex(
                    m_pAutoDJTableModel->index(row, 0),
                    QItemSelectionModel::ClearAndSelect |
                            QItemSelectionModel::Rows);
        }
    }
    m_rowToRestore = -1;
    m_selectionRestorePending = false;
    // Emitted even if the row number did not change: the model contents
    // may have, so listeners need to reload the entry.
    emit currentQueueRowChanged(row);
}
