#pragma once

#include <QList>
#include <QString>

#include "library/trackset/crate/crateid.h"
#include "track/trackid.h"

class QWidget;
class PlaylistDAO;
class TrackCollectionManager;

namespace mixxx {

struct DuplicateAddResult {
    QList<TrackId> tracksToAdd; // what the caller should actually add
    bool cancelled = false;     // true => add nothing
};

// Core: candidates vs. the ids already present in the destination.
DuplicateAddResult confirmDuplicateAdd(
        QWidget* parent,
        const QList<TrackId>& candidates,
        const QList<TrackId>& existingInDestination,
        const QString& destinationName);

// Playlist/AutoDJ/shortlist convenience (existing set from PlaylistDAO).
DuplicateAddResult confirmDuplicateAddToPlaylist(
        QWidget* parent,
        const QList<TrackId>& candidates,
        int playlistId,
        PlaylistDAO& playlistDao,
        const QString& destinationName);

// Crate convenience.
DuplicateAddResult confirmDuplicateAddToCrate(
        QWidget* parent,
        const QList<TrackId>& candidates,
        CrateId crateId,
        TrackCollectionManager* pTrackCollectionManager,
        const QString& destinationName);

} // namespace mixxx
