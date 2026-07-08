#pragma once

#include <optional>

#include "library/trackset/tracksettablemodel.h"
#include "util/duration.h"

class PlaylistTableModel final : public TrackSetTableModel {
    Q_OBJECT

  public:
    PlaylistTableModel(QObject* parent,
            TrackCollectionManager* pTrackCollectionManager,
            const char* settingsNamespace,
            bool keepHiddenTracks = false);
    ~PlaylistTableModel() final = default;

    void selectPlaylist(int playlistId = -1 /* kInvalidPlaylistId */);
    int getPlaylist() const {
        return m_iPlaylistId;
    }

    bool appendTrack(TrackId trackId);
    void moveTrack(const QModelIndex& sourceIndex, const QModelIndex& destIndex) override;
    void removeTrack(const QModelIndex& index);
    void shuffleTracks(const QModelIndexList& shuffle = QModelIndexList(),
            const QModelIndex& exclude = QModelIndex());
    void orderTracksByCurrPos();

    bool isColumnInternal(int column) final;
    bool isColumnHiddenByDefault(int column) final;
    /// This function should only be used by AUTODJ
    void removeTracks(const QModelIndexList& indices) final;
    /// Returns the number of successful additions.
    int addTracksWithTrackIds(const QModelIndex& index,
            const QList<TrackId>& trackIds,
            int* pOutInsertionPos) final;
    bool isLocked() final;

    /// Get the total duration of all tracks referenced by the given model indices
    mixxx::Duration getTotalDuration(const QModelIndexList& indices);

    /// Returns the per-entry Auto DJ transition time (in seconds, signed like
    /// the global transition time: positive = crossfade overlap, negative =
    /// gap) stored for the given model row, or std::nullopt if the entry has
    /// no override (PlaylistTracks.transition_time is NULL).
    std::optional<double> getTransitionTimeForRow(int row) const;

    /// Persist the per-entry Auto DJ transition time for the entry shown at the
    /// given model row. std::nullopt clears the override (revert to the
    /// global transition time). The edited cell is refreshed in place via
    /// setTableColumnValue() instead of a full select() rebuild, so attached
    /// views keep their selection. Called by TransitionDelegate, because the
    /// model's setData()/setTrackValueForColumn() path is sealed (final) and
    /// only knows how to write track properties, not PlaylistTracks columns.
    void setTransitionTimeForRow(int row, std::optional<double> seconds);
    const QList<int> getSelectedPositions(const QModelIndexList& indices) const override;

    Capabilities getCapabilities() const final;

    QString modelKey(bool noSearch) const override;

  private slots:
    void playlistsChanged(const QSet<int>& playlistIds);

  signals:
    void firstTrackChanged();

  private:
    void initSortColumnMapping() override;

    int m_iPlaylistId;
    bool m_keepHiddenTracks;
    QHash<int, QString> m_searchTexts;
};
