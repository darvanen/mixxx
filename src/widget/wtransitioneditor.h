#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QWidget>
#include <optional>

#include "preferences/usersettings.h"
#include "track/track.h"
#include "widget/wbasewidget.h"

class ControlProxy;
class Library;
class PlayerManager;
class PlaylistTableModel;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QStackedLayout;
class QTimer;

/// Visualizes the Auto DJ transition between two adjacent queue entries as
/// two waveform lanes (outgoing on top, incoming below) sharing one
/// wall-clock time axis. Wall-clock t = 0 is anchored at the outgoing
/// track's outro end (the moment its deck stops).
///
/// Each lane shows the track's volume envelope, drawn from its cues only:
/// - Outgoing: full volume until the outro start, a linear fade-out ramp
///   down to zero at the outro end.
/// - Incoming: zero until the intro start, a linear fade-in ramp up to full
///   at the intro end.
/// The four ramp endpoints are draggable handles (dots on the envelope):
/// - A = outro start (fade-out begin), B = outro end (stop point),
/// - C = intro start (audio enters), D = intro end (fade-in complete).
/// Dragging a dot moves that cue endpoint within its own track, clamped to
/// 0 <= start <= end <= duration.
///
/// The spacing value v does not shape the envelopes; it only positions the
/// incoming lane horizontally so that the intro start lands at wall-clock
/// -v (v > 0 overlap, v = 0 butt, v < 0 true silence gap of |v| seconds).
/// Dragging the incoming lane's body changes v.
///
/// A plain click (press+release without movement, not on a handle dot) in
/// either lane requests an audition of the transition from the clicked
/// wall-clock point via auditionRequested().
class WTransitionOverlapView : public QWidget {
    Q_OBJECT
  public:
    explicit WTransitionOverlapView(QWidget* pParent);
    ~WTransitionOverlapView() override = default;

    /// Replaces the displayed track pair and resets the ramp endpoints from
    /// the tracks' cues (with the engine's fallbacks for missing cues). The
    /// override value is cleared; call setValue() afterwards to restore it.
    /// A null outgoing track means "no deck track for the outgoing side"
    /// (only possible for queue row 0).
    void setTracks(TrackPointer pOutgoingTrack,
            TrackPointer pIncomingTrack,
            const QImage& outgoingOverview,
            const QImage& incomingOverview);

    /// std::nullopt means "no override, use the global transition time".
    void setValue(std::optional<double> seconds);
    std::optional<double> value() const {
        if (m_hasOverride) {
            return m_valueSeconds;
        }
        return std::nullopt;
    }

    /// While the headphone preview plays, a thin vertical line is drawn
    /// across both lanes at this wall-clock position. std::nullopt hides
    /// the playhead.
    void setPlayheadWallSeconds(std::optional<double> wallSeconds);

    /// While a preview session is active the view shows a Stop overlay
    /// button in its top-right corner and Esc requests a stop; both emit
    /// stopRequested().
    void setPreviewActive(bool active);

    QSize minimumSizeHint() const override {
        // The height must stay low enough that the view plus the editor's
        // control row fit into a tight skin allotment.
        return QSize(400, 80);
    }

  signals:
    /// Emitted while a body drag changes (or creates) the override value.
    void valueEdited(double seconds);
    /// Emitted when a body drag that changed the value is released.
    void valueCommitted(double seconds);
    /// Emitted when a handle drag is released with a moved ramp endpoint.
    /// The value is the endpoint's new position in seconds within its own
    /// track.
    void outroStartCommitted(double seconds);
    void outroEndCommitted(double seconds);
    void introStartCommitted(double seconds);
    void introEndCommitted(double seconds);
    /// Emitted for a plain click in either lane (not on a handle dot, no
    /// drag movement): audition the transition from this wall-clock point.
    void auditionRequested(double wallClockSeconds);
    /// Emitted by the Stop overlay button and by Esc while a preview is
    /// active: stop the running preview.
    void stopRequested();

  protected:
    void paintEvent(QPaintEvent* pEvent) override;
    void mousePressEvent(QMouseEvent* pEvent) override;
    void mouseMoveEvent(QMouseEvent* pEvent) override;
    void mouseReleaseEvent(QMouseEvent* pEvent) override;
    void leaveEvent(QEvent* pEvent) override;
    void keyPressEvent(QKeyEvent* pEvent) override;

  private:
    enum class DragTarget {
        None,
        OutroStartHandle,
        OutroEndHandle,
        IntroStartHandle,
        IntroEndHandle,
        IncomingBody,
    };

    double effectiveValue() const {
        return m_hasOverride ? m_valueSeconds : 0.0;
    }
    double halfWindowSeconds() const;
    double wallClockToX(double wallSeconds) const;
    double xToWallClock(double x) const;
    /// Wall-clock time where the incoming track's intro start lands.
    double incomingStartWallSeconds() const {
        return -effectiveValue();
    }
    QRectF outgoingLaneRect() const;
    QRectF incomingLaneRect() const;
    // Positions of the four envelope handle dots in widget coordinates.
    QPointF outroStartHandlePos() const;
    QPointF outroEndHandlePos() const;
    QPointF introStartHandlePos() const;
    QPointF introEndHandlePos() const;
    QRectF stopButtonRect() const;
    DragTarget hitTest(const QPointF& pos) const;
    void updateHoverCursor(const QPointF& pos);
    void maybeEmitAuditionClick(QMouseEvent* pEvent);
    void drawLane(QPainter* pPainter,
            const QRectF& lane,
            const QImage& overview,
            double durationSeconds,
            double laneOriginWallSeconds,
            const QString& emptyText) const;
    void drawEnvelopes(QPainter* pPainter) const;

    TrackPointer m_pOutgoingTrack;
    TrackPointer m_pIncomingTrack;
    QImage m_outgoingOverview;
    QImage m_incomingOverview;
    double m_outgoingDurationSeconds;
    double m_incomingDurationSeconds;

    // Track-time positions (seconds within the respective track) of the
    // four fade ramp endpoints. The "initial" values hold the last
    // persisted position so wiggling a handle back to where it started does
    // not rewrite the cue.
    double m_outroStartSeconds;
    double m_outroEndSeconds;
    double m_introStartSeconds;
    double m_introEndSeconds;
    double m_initialOutroStartSeconds;
    double m_initialOutroEndSeconds;
    double m_initialIntroStartSeconds;
    double m_initialIntroEndSeconds;

    bool m_hasOverride;
    double m_valueSeconds;

    DragTarget m_dragTarget;
    bool m_dragValueChanged;
    double m_dragStartX;
    double m_dragSecondsPerPixel;
    double m_dragStartValueSeconds;
    // Drag-start position of the ramp endpoint being dragged (only one
    // handle can be dragged at a time).
    double m_dragStartAnchorSeconds;

    // A press in a lane (not on a handle dot) is a click candidate; if the
    // pointer stays within the click threshold until release, it requests
    // an audition instead of editing anything.
    bool m_pressIsClickCandidate;
    QPointF m_pressPos;

    std::optional<double> m_playheadWallSeconds;

    // A preview session is active: show the Stop overlay button and let
    // Esc stop the preview.
    bool m_previewActive;
    bool m_stopButtonHovered;
};

/// Persistent skin-embedded editor for the per-entry Auto DJ transition of
/// the currently selected queue entry. The selected row is pushed in by the
/// WAutoDJQueue panel via setQueueRow(). Changes are applied live: the
/// per-entry transition time is persisted through
/// PlaylistTableModel::setTransitionTimeForRow() on spin box edits and body
/// drag release, and the intro/outro cue endpoints are written on handle
/// drag release.
///
/// For row 0 the outgoing side is the track loaded in the currently playing
/// Auto DJ deck ([Channel1]/[Channel2]) since there is no queue entry above.
class WTransitionEditor : public QWidget, public WBaseWidget {
    Q_OBJECT
  public:
    WTransitionEditor(QWidget* pParent,
            UserSettingsPointer pConfig,
            Library* pLibrary,
            PlayerManager* pPlayerManager);
    ~WTransitionEditor() override;

    QSize sizeHint() const override {
        // Preferred footprint in the skin; the internal layout degrades
        // gracefully (the view shrinks, the control row keeps its height)
        // when the skin grants less.
        return QSize(400, 160);
    }

  public slots:
    /// Shows the editor for the Auto DJ queue entry at the given row.
    /// A negative row is a transient "no selection": the editor keeps its
    /// last-rendered entry while the queue still has rows and only shows
    /// the placeholder when the queue is truly empty. An out-of-range row
    /// is clamped to the last row.
    void setQueueRow(int row);

  protected:
    void hideEvent(QHideEvent* pEvent) override;
    void keyPressEvent(QKeyEvent* pEvent) override;

  private slots:
    void slotSpinBoxValueChanged(double value);
    void slotSpinBoxEditingFinished();
    void slotViewValueEdited(double value);
    void slotViewValueCommitted(double value);
    void slotOutroStartCommitted(double seconds);
    void slotOutroEndCommitted(double seconds);
    void slotIntroStartCommitted(double seconds);
    void slotIntroEndCommitted(double seconds);
    void slotSetOverrideClicked();
    void slotUseDefaultClicked();
    void slotPreviewClicked();
    void slotPreviewTick();
    void slotAuditionRequested(double wallSeconds);

  private:
    // Per-preview-deck control handles, created lazily once the preview
    // decks exist. The ControlProxy objects are parented to the editor.
    struct PreviewDeckControls {
        ControlProxy* pPlay{nullptr};
        ControlProxy* pPlayPosition{nullptr};
        // The fade ramps drive pregain, not the channel fader: headphone
        // monitoring is pre-fade listen (EngineMixer applies one flat gain
        // per PFL channel and never consults the fader), while pregain is
        // applied inside the channel before the headphone tap.
        ControlProxy* pPregain{nullptr};
        ControlProxy* pVolume{nullptr};
        ControlProxy* pPfl{nullptr};
    };

    enum class PreviewState {
        Inactive,
        // Waiting for the async track load(s) into the preview decks.
        Loading,
        Playing,
    };

    TrackPointer resolveDeckOutgoingTrack() const;
    QImage cachedOverviewFor(const TrackPointer& pTrack) const;
    void showDefaultState();
    void showOverrideState(double value);
    void updateReadout();
    void persistValue(std::optional<double> seconds);

    double previewTransitionValue() const;
    /// Wall-clock start of the Preview button's session: a lead-in before
    /// the first interesting moment of the transition.
    double defaultPreviewWallStart() const;
    void ensurePreviewDeckControls();
    /// (Re)starts the headphone preview from the given wall-clock time
    /// (t = 0 at the outgoing track's outro end). Restarting reuses preview
    /// decks that already hold the right tracks.
    void startPreviewAt(double wallStartSeconds);
    void beginPreviewPlayback();
    void stopPreview();
    void disconnectPreviewLoadConnections();
    void seekPreviewDeck(const PreviewDeckControls& deck,
            double seconds,
            double durationSeconds);
    double previewOutgoingVolumeAt(double elapsed) const;
    double previewIncomingVolumeAt(double elapsed) const;

    const UserSettingsPointer m_pConfig;
    Library* const m_pLibrary;
    PlayerManager* const m_pPlayerManager;
    // Owned by the AutoDJProcessor, we do NOT take ownership.
    PlaylistTableModel* m_pModel;
    int m_row;
    TrackPointer m_pOutgoingTrack;
    TrackPointer m_pIncomingTrack;
    QImage m_outgoingOverview;
    QImage m_incomingOverview;

    QStackedLayout* m_pStack;
    QLabel* m_pHintLabel;
    QWidget* m_pEditorPage;
    WTransitionOverlapView* m_pView;
    QLabel* m_pReadoutLabel;
    QDoubleSpinBox* m_pValueSpinBox;
    QPushButton* m_pSetButton;
    QPushButton* m_pUseDefaultButton;
    QPushButton* m_pPreviewButton;

    // Headphone preview session state. The generation counter invalidates
    // async track-load callbacks of a preview that has been stopped or
    // restarted in the meantime.
    QTimer* m_pPreviewTimer;
    QElapsedTimer m_previewClock;
    PreviewDeckControls m_previewDeckControls[2];
    QList<QMetaObject::Connection> m_previewLoadConnections;
    PreviewState m_previewState;
    int m_previewGeneration;
    int m_previewPendingLoads;
    // Timeline of the running preview. "Elapsed" values are wall-clock
    // seconds since playback started. The outgoing deck's volume follows
    // its outro ramp and the deck stops at the ramp's end; the incoming
    // deck starts at m_previewIncomingStartElapsed (true silence for
    // negative spacing) with its volume following the intro ramp.
    bool m_previewHasOutgoing;
    // Wall-clock time at which the running preview's playback started;
    // wall = m_previewWallStartSeconds + elapsed drives the playhead.
    double m_previewWallStartSeconds;
    double m_previewOutgoingStartSeconds;
    double m_previewOutroStartElapsed;
    double m_previewOutroEndElapsed;
    double m_previewIncomingSeekSeconds;
    double m_previewIncomingStartElapsed;
    double m_previewIntroStartElapsed;
    double m_previewIntroEndElapsed;
    double m_previewEndElapsed;
    bool m_previewIncomingStarted;
    bool m_previewOutgoingStopped;
};
