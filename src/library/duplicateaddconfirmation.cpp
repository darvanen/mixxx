#include "library/duplicateaddconfirmation.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>

#include "library/dao/playlistdao.h"
#include "library/trackcollection.h"
#include "library/trackcollectionmanager.h"
#include "library/trackset/crate/cratestorage.h"
#include "util/assert.h"

namespace mixxx {

namespace {

// Session-scoped policy, mirroring WTrackMenu::s_confirmForAutoDjReplace
// (src/widget/wtrackmenu.cpp:103): reset on every process restart, valid
// for the lifetime of the running Mixxx instance.
enum class Policy {
    Ask,
    AlwaysAddAll,
    AlwaysSkip,
};

Policy s_policy = Policy::Ask;

} // namespace

DuplicateAddResult confirmDuplicateAdd(
        QWidget* parent,
        const QList<TrackId>& candidates,
        const QList<TrackId>& existingInDestination,
        const QString& destinationName) {
    const QSet<TrackId> existingSet(
            existingInDestination.begin(), existingInDestination.end());

    QList<TrackId> duplicates;
    for (const auto& trackId : candidates) {
        if (existingSet.contains(trackId)) {
            duplicates.append(trackId);
        }
    }

    if (duplicates.isEmpty()) {
        return {candidates, false};
    }

    if (s_policy == Policy::AlwaysAddAll) {
        return {candidates, false};
    }
    if (s_policy == Policy::AlwaysSkip) {
        QList<TrackId> filtered;
        filtered.reserve(candidates.size() - duplicates.size());
        for (const auto& trackId : candidates) {
            if (!existingSet.contains(trackId)) {
                filtered.append(trackId);
            }
        }
        return {filtered, false};
    }

    QMessageBox msg(parent);
    msg.setIcon(QMessageBox::Question);
    msg.setWindowTitle(QObject::tr("Duplicate tracks"));
    msg.setText(
            QObject::tr("%1 of the %2 selected tracks are already in \"%3\".")
                    .arg(duplicates.size())
                    .arg(candidates.size())
                    .arg(destinationName));

    QCheckBox notAgainCB(QObject::tr("Don't ask again during this session"));
    notAgainCB.setCheckState(Qt::Unchecked);
    msg.setCheckBox(&notAgainCB);

    QAbstractButton* pAddAnywayButton = msg.addButton(
            QObject::tr("Add anyway"), QMessageBox::AcceptRole);
    QAbstractButton* pSkipButton = msg.addButton(
            QObject::tr("Skip duplicate tracks"), QMessageBox::AcceptRole);
    QAbstractButton* pCancelButton = msg.addButton(QMessageBox::Cancel);
    msg.setEscapeButton(pCancelButton);

    msg.exec();

    QAbstractButton* pClicked = msg.clickedButton();
    if (pClicked == pCancelButton || pClicked == nullptr) {
        return {QList<TrackId>(), true};
    }

    DuplicateAddResult result;
    if (pClicked == pAddAnywayButton) {
        result.tracksToAdd = candidates;
        if (notAgainCB.isChecked()) {
            s_policy = Policy::AlwaysAddAll;
        }
    } else {
        DEBUG_ASSERT(pClicked == pSkipButton);
        result.tracksToAdd.reserve(candidates.size() - duplicates.size());
        for (const auto& trackId : candidates) {
            if (!existingSet.contains(trackId)) {
                result.tracksToAdd.append(trackId);
            }
        }
        if (notAgainCB.isChecked()) {
            s_policy = Policy::AlwaysSkip;
        }
    }
    return result;
}

DuplicateAddResult confirmDuplicateAddToPlaylist(
        QWidget* parent,
        const QList<TrackId>& candidates,
        int playlistId,
        PlaylistDAO& playlistDao,
        const QString& destinationName) {
    const QList<TrackId> existingInDestination = playlistDao.getTrackIds(playlistId);
    return confirmDuplicateAdd(parent, candidates, existingInDestination, destinationName);
}

DuplicateAddResult confirmDuplicateAddToCrate(
        QWidget* parent,
        const QList<TrackId>& candidates,
        CrateId crateId,
        TrackCollectionManager* pTrackCollectionManager,
        const QString& destinationName) {
    QList<TrackId> existingInDestination;
    CrateTrackSelectResult crateTracks(
            pTrackCollectionManager->internalCollection()
                    ->crates()
                    .selectCrateTracksSorted(crateId));
    while (crateTracks.next()) {
        existingInDestination.append(crateTracks.trackId());
    }
    return confirmDuplicateAdd(parent, candidates, existingInDestination, destinationName);
}

} // namespace mixxx
