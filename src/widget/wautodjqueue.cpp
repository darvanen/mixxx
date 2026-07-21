#include "widget/wautodjqueue.h"

#include <QHeaderView>
#include <QItemSelectionModel>
#include <QStackedWidget>
#include <QTabBar>
#include <QVBoxLayout>
#include <QtDebug>
#include <algorithm>

#include "control/controlproxy.h"
#include "controllers/keyboard/keyboardeventfilter.h"
#include "library/columncache.h"
#include "library/library.h"
#include "library/playlisttablemodel.h"
#include "library/tabledelegates/autodjqueuedelegate.h"
#include "moc_wautodjqueue.cpp"
#include "util/assert.h"
#include "util/parented_ptr.h"
#include "widget/wlibrary.h"
#include "widget/wtracktableview.h"

namespace {
constexpr int kQueueTabIndex = 0;
constexpr int kShortlistTabIndex = 1;
} // namespace

WAutoDJQueue::WAutoDJQueue(QWidget* pParent,
        UserSettingsPointer pConfig,
        Library* pLibrary,
        KeyboardEventFilter* pKeyboard)
        : QWidget(pParent),
          WBaseWidget(this),
          m_pLayout(new QVBoxLayout(this)),
          m_pTabBar(new QTabBar(this)),
          m_pStack(new QStackedWidget(this)),
          m_pTrackTableView(new WTrackTableView(this,
                  pConfig,
                  pLibrary,
                  WLibrary::kDefaultTrackTableBackgroundColorOpacity)),
          m_pAutoDJTableModel(nullptr),
          m_pQueueDelegate(nullptr),
          m_pShortlistTableView(new WTrackTableView(this,
                  pConfig,
                  pLibrary,
                  WLibrary::kDefaultTrackTableBackgroundColorOpacity)),
          m_pShortlistTableModel(nullptr),
          m_pShortlistDelegate(nullptr),
          m_rowToRestore(-1),
          m_selectionRestorePending(false) {
    m_pTabBar->addTab(tr("Queue"));
    m_pTabBar->addTab(tr("Shortlist"));
    m_pTabBar->setExpanding(true);
    m_pTabBar->setDrawBase(false);

    m_pStack->addWidget(m_pTrackTableView);     // kQueueTabIndex
    m_pStack->addWidget(m_pShortlistTableView); // kShortlistTabIndex

    m_pLayout->setContentsMargins(0, 0, 0, 0);
    m_pLayout->setSpacing(0);
    m_pLayout->addWidget(m_pTabBar);
    m_pLayout->addWidget(m_pStack, 1);

    m_pTrackTableView->installEventFilter(pKeyboard);
    m_pShortlistTableView->installEventFilter(pKeyboard);

    // A double-click in the Shortlist copies the track into the Auto DJ queue.
    m_pShortlistTableView->setDoubleClickTarget(
            WTrackTableView::DoubleClickTarget::CopyToAutoDJ);

    for (WTrackTableView* pView : {m_pTrackTableView, m_pShortlistTableView}) {
        connect(pView,
                &WTrackTableView::loadTrack,
                pLibrary,
                &Library::slotLoadTrack);
        connect(pView,
                &WTrackTableView::loadTrackToPlayer,
                pLibrary,
                &Library::slotLoadTrackToPlayer);
        // Row heights are derived from the delegate's three-line layout. A
        // font change alters the required height, so re-apply it after every
        // font update. Library::setTrackTableRowHeight is deliberately NOT
        // connected: it would shrink the rows back to the single-line height.
        connect(pLibrary,
                &Library::setTrackTableFont,
                pView,
                [this, pView](const QFont& font) {
                    pView->setTrackTableFont(font);
                    applyMultiLineRowHeight(pView,
                            pView == m_pTrackTableView ? m_pQueueDelegate
                                                       : m_pShortlistDelegate);
                });
        connect(pLibrary,
                &Library::setSelectedClick,
                pView,
                &WTrackTableView::setSelectedClick);
        pView->setTrackTableFont(pLibrary->getTrackTableFont());
        pView->setSelectedClick(pLibrary->selectedClickEnabled());
    }

    // Distinct drag-and-drop identifiers: drops whose source identifier
    // matches the receiver's own are rejected as self-drops, so the panel
    // tables need identifiers that differ from the main library ("library")
    // and from each other.
    m_pTrackTableView->setSourceIdentifier(QStringLiteral("autodjqueue"));
    m_pShortlistTableView->setSourceIdentifier(QStringLiteral("shortlist"));

    // Queue tab: shares the model owned by AutoDJProcessor (do NOT own it).
    m_pAutoDJTableModel = pLibrary->autoDJTableModel();
    if (m_pAutoDJTableModel) {
        m_pTrackTableView->loadTrackModel(m_pAutoDJTableModel);
        m_pQueueDelegate = setupQueueColumns(m_pTrackTableView, m_pAutoDJTableModel);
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

    // Shortlist tab: the persistent Shortlist model owned by the Library.
    m_pShortlistTableModel = pLibrary->shortlistTableModel();
    if (m_pShortlistTableModel) {
        m_pShortlistTableView->loadTrackModel(m_pShortlistTableModel);
        m_pShortlistDelegate =
                setupQueueColumns(m_pShortlistTableView, m_pShortlistTableModel);
    } else {
        qWarning() << "WAutoDJQueue: Shortlist model is not available,"
                   << "the Shortlist tab will remain empty";
    }

    // Panel controls (ControlObjects owned by the Library, created before the
    // skin was parsed).
    m_pActiveTabControl = make_parented<ControlProxy>(
            ConfigKey(QStringLiteral("[Shortlist]"), QStringLiteral("active_tab")),
            this);
    m_pShowPanelControl = make_parented<ControlProxy>(
            ConfigKey(QStringLiteral("[Shortlist]"), QStringLiteral("show_panel")),
            this);
    m_pAutoDJEnabledControl = make_parented<ControlProxy>(
            ConfigKey(QStringLiteral("[AutoDJ]"), QStringLiteral("enabled")),
            this);

    // Start on the tab named by the control (defaults to the Queue).
    const int initialTab =
            static_cast<int>(m_pActiveTabControl->get()) == kShortlistTabIndex
            ? kShortlistTabIndex
            : kQueueTabIndex;
    m_pTabBar->setCurrentIndex(initialTab);
    m_pStack->setCurrentIndex(initialTab);
    m_pActiveTabControl->set(initialTab);
    connect(m_pTabBar,
            &QTabBar::currentChanged,
            this,
            &WAutoDJQueue::slotTabChanged);

    // Force the panel open (and keep it open) while Auto DJ is enabled.
    m_pAutoDJEnabledControl->connectValueChanged(
            this, &WAutoDJQueue::slotAutoDJEnabledChanged);
    m_pShowPanelControl->connectValueChanged(
            this, &WAutoDJQueue::slotShowPanelChanged);
    if (m_pAutoDJEnabledControl->get() != 0.0) {
        m_pShowPanelControl->set(1.0);
    }
}

WAutoDJQueue::~WAutoDJQueue() = default;

AutoDJQueueDelegate* WAutoDJQueue::setupQueueColumns(
        WTrackTableView* pView, PlaylistTableModel* pModel) {
    // loadTrackModel() installed a WTrackTableViewHeader that persists its
    // state as a model setting ("header_state_pb"). Replace it with a plain
    // QHeaderView so the single-column layout is neither saved on shutdown
    // (which would hide almost every column in a full table view of the same
    // model on the next start) nor clobbered by that view's saved state. A
    // plain header also never gets saveHeaderState() called on it, because
    // WTrackTableView only saves headers that cast to WTrackTableViewHeader.
    auto* pHeader = new QHeaderView(Qt::Horizontal, pView);
    pView->setHorizontalHeader(pHeader);
    pHeader->hide();

    const int titleColumn =
            pModel->fieldIndex(ColumnCache::COLUMN_LIBRARYTABLE_TITLE);
    VERIFY_OR_DEBUG_ASSERT(titleColumn >= 0) {
        return nullptr;
    }
    // Hide everything except the title column; the delegate pulls position,
    // artist, duration, BPM and transition data from the model directly, so
    // those columns do not need to be visible.
    const int columnCount = pModel->columnCount();
    for (int i = 0; i < columnCount; ++i) {
        pHeader->setSectionHidden(i, i != titleColumn);
    }
    // The single visible column fills the entire viewport width.
    pHeader->setSectionResizeMode(titleColumn, QHeaderView::Stretch);

    // Paint each entry as three stacked text lines. The delegate replaces
    // whatever delegateForColumn() assigned to the title column. The view does
    // not own delegates, so delete the old one like
    // WTrackTableView::loadTrackModel() does.
    auto* pDelegate = new AutoDJQueueDelegate(pView);
    QAbstractItemDelegate* pOldDelegate =
            pView->itemDelegateForColumn(titleColumn);
    pView->setItemDelegateForColumn(titleColumn, pDelegate);
    delete pOldDelegate;

    applyMultiLineRowHeight(pView, pDelegate);
    return pDelegate;
}

void WAutoDJQueue::applyMultiLineRowHeight(
        WTrackTableView* pView, AutoDJQueueDelegate* pDelegate) {
    if (!pDelegate) {
        // A font change can arrive before the model (and thus the delegate)
        // is available.
        return;
    }
    pView->verticalHeader()->setDefaultSectionSize(
            pDelegate->preferredRowHeight());
}

int WAutoDJQueue::currentQueueRow() const {
    const QModelIndex current = m_pTrackTableView->currentIndex();
    return current.isValid() ? current.row() : -1;
}

void WAutoDJQueue::slotTabChanged(int index) {
    m_pStack->setCurrentIndex(index);
    if (m_pActiveTabControl) {
        m_pActiveTabControl->set(index);
    }
}

void WAutoDJQueue::slotAutoDJEnabledChanged(double value) {
    if (value != 0.0 && m_pShowPanelControl) {
        // Auto DJ just started: make sure the queue is visible.
        m_pShowPanelControl->set(1.0);
    }
}

void WAutoDJQueue::slotShowPanelChanged(double value) {
    if (value == 0.0 && m_pAutoDJEnabledControl &&
            m_pAutoDJEnabledControl->get() != 0.0) {
        // The panel may not be hidden while Auto DJ is running.
        m_pShowPanelControl->set(1.0);
    }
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
