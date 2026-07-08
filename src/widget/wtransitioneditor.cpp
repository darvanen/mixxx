#include "widget/wtransitioneditor.h"

#include <QDoubleSpinBox>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QStackedLayout>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <limits>

#include "control/controlobject.h"
#include "control/controlproxy.h"
#include "library/dao/analysisdao.h"
#include "library/library.h"
#include "library/playlisttablemodel.h"
#include "mixer/basetrackplayer.h"
#include "mixer/playermanager.h"
#include "moc_wtransitioneditor.cpp"
#include "skin/legacy/skincontext.h"
#include "track/beats.h"
#include "track/cue.h"
#include "util/db/dbconnectionpooled.h"
#include "waveform/renderers/waveformoverviewrenderer.h"
#include "waveform/renderers/waveformsignalcolors.h"
#include "waveform/waveform.h"
#include "waveform/waveformfactory.h"

namespace {

// Extra wall-clock seconds framed on each side of the transition region
// when a new track pair is loaded.
constexpr double kFramePaddingSeconds = 10.0;
constexpr double kMaxTransitionSeconds = 600.0;
// Mousewheel zoom factor per notch step and the zoom range of the view
// transform.
constexpr double kZoomStepFactor = 1.15;
constexpr double kMinSecondsPerPixel = 0.002;
constexpr double kMaxSecondsPerPixel = 10.0;
// Envelope handle dots: drawn radius and the (larger) grab zone radius.
constexpr double kHandleRadiusPx = 3.5;
constexpr double kHandleGrabRadiusPx = 8.0;
// Vertical inset of the envelope's full/zero levels inside a lane.
constexpr double kEnvelopePadPx = 3.0;
// Handle drags smaller than this are treated as "not moved" so we do not
// rewrite cues that the user only wiggled back to their original position.
constexpr double kMinAnchorMoveSeconds = 0.01;
// A press that travels less than this many pixels before release is a
// click (which auditions from the clicked point) rather than a drag; body
// drags only start changing the value beyond this distance.
constexpr double kClickDragThresholdPx = 4.0;
// Layout of the hint text band at the top of the view and of the beat
// ruler strips above the outgoing lane and below the incoming lane.
constexpr double kHintBandPx = 20.0;
constexpr double kRulerHeightPx = 14.0;
constexpr double kRulerTickPx = 4.0;
constexpr double kRulerTallTickPx = 7.0;
// Ruler density guard: ticks thin out to every 4th and then every 16th
// beat once the drawn ticks would crowd below the tick spacing minimum;
// beat-count labels need at least the label spacing between labeled ticks.
constexpr double kMinBeatTickSpacingPx = 3.0;
constexpr double kMinBeatLabelSpacingPx = 24.0;
constexpr int kRulerLabelFontPx = 9;
// Hard cap on drawn ticks per ruler, a safety net against degenerate
// beatgrids at extreme zoom-out.
constexpr int kMaxRulerTicks = 10000;
// Ephemeral value readout bubble near the cursor during value drags.
constexpr double kBubbleOffsetPx = 12.0;
constexpr double kBubblePaddingXPx = 6.0;
constexpr double kBubblePaddingYPx = 3.0;
constexpr double kBubbleRadiusPx = 4.0;
constexpr int kBubbleFontPx = 10;

// Headphone preview: seconds of context played before the transition
// region and after it, and the volume ramp update interval.
constexpr double kPreviewLeadInSeconds = 5.0;
constexpr double kPreviewTailSeconds = 5.0;
constexpr int kPreviewTickIntervalMs = 30;
// Debounce interval for queue row changes: the synchronous track fetch and
// waveform render only run once the selection has settled for this long.
constexpr int kQueueRowLoadDelayMs = 50;
// Mirrors AutoDJProcessor's transition preference, used when the entry has
// no override.
const QString kAutoDjPreferenceGroup = QStringLiteral("[Auto DJ]");
const QString kTransitionPreferenceName = QStringLiteral("Transition");
constexpr double kTransitionPreferenceDefault = 10.0;

const QColor kBackgroundColor(0x18, 0x18, 0x18);
const QColor kLaneColor(0x26, 0x26, 0x26);
const QColor kTrackExtentColor(0x10, 0x10, 0x10);
const QColor kOverlapShadeColor(64, 160, 255, 48);
const QColor kGapShadeColor(0, 0, 0, 110);
const QColor kGapHatchColor(255, 255, 255, 26);
const QColor kEnvelopeColor(0xff, 0xd5, 0x4f);
const QColor kEnvelopeDimmedColor(0x80, 0x80, 0x80);
const QColor kOutroHandleColor(0xff, 0x8c, 0x00);
const QColor kIntroHandleColor(0x2e, 0xd5, 0x73);
const QColor kHintTextColor(0xa0, 0xa0, 0xa0);
const QColor kPlayheadColor(0xff, 0xff, 0xff, 0xc8);
const QColor kBubbleColor(0x20, 0x20, 0x20, 0xdc);
const QColor kBubbleBorderColor(0x70, 0x70, 0x70);

// Stop overlay button shown in the view's top-right corner while a preview
// is active.
constexpr double kStopButtonWidth = 60.0;
constexpr double kStopButtonHeight = 22.0;
constexpr double kStopButtonMarginPx = 6.0;
constexpr double kStopButtonRadiusPx = 4.0;
constexpr double kStopIconSizePx = 8.0;
const QColor kStopButtonColor(0x30, 0x30, 0x30, 0xdc);
const QColor kStopButtonHoverColor(0x52, 0x52, 0x52, 0xe6);
const QColor kStopButtonBorderColor(0x90, 0x90, 0x90);
const QColor kStopButtonTextColor(0xf0, 0xf0, 0xf0);

double trackDurationSeconds(const TrackPointer& pTrack) {
    if (!pTrack) {
        return 0.0;
    }
    const double duration = pTrack->getDuration();
    return duration > 0 ? duration : 0.0;
}

double framePosToSeconds(const TrackPointer& pTrack,
        mixxx::audio::FramePos position,
        double fallbackSeconds) {
    if (!pTrack || !position.isValid()) {
        return fallbackSeconds;
    }
    const mixxx::audio::SampleRate sampleRate = pTrack->getSampleRate();
    if (!sampleRate.isValid()) {
        return fallbackSeconds;
    }
    return position.value() / sampleRate;
}

mixxx::audio::FramePos secondsToFramePos(const TrackPointer& pTrack, double seconds) {
    if (!pTrack) {
        return mixxx::audio::kInvalidFramePos;
    }
    const mixxx::audio::SampleRate sampleRate = pTrack->getSampleRate();
    if (!sampleRate.isValid()) {
        return mixxx::audio::kInvalidFramePos;
    }
    return mixxx::audio::FramePos(seconds * sampleRate);
}

/// A linear volume fade ramp within one track, in track-time seconds.
struct FadeRamp {
    double start;
    double end;
};

/// Outro fade-out ramp [start, end] of the track: volume 1 at start falling
/// linearly to 0 at end; the deck stops at end. Fallbacks match the Auto DJ
/// engine: end = outro end cue, else the last sound (end of the N60dBSound
/// cue), else the track end; start = outro start cue, else end (no fade,
/// cut).
FadeRamp outroRampForTrack(const TrackPointer& pTrack) {
    const double duration = trackDurationSeconds(pTrack);
    if (!pTrack) {
        return {duration, duration};
    }
    const CuePointer pOutroCue = pTrack->findCueByType(mixxx::CueType::Outro);
    double end = -1.0;
    if (pOutroCue) {
        const double seconds = framePosToSeconds(
                pTrack, pOutroCue->getEndPosition(), -1.0);
        if (seconds > 0 && seconds <= duration) {
            end = seconds;
        }
    }
    if (end < 0) {
        const CuePointer pSoundCue =
                pTrack->findCueByType(mixxx::CueType::N60dBSound);
        if (pSoundCue && pSoundCue->getLengthFrames() > 0.0) {
            const double seconds = framePosToSeconds(
                    pTrack, pSoundCue->getEndPosition(), -1.0);
            if (seconds > 0 && seconds <= duration) {
                end = seconds;
            }
        }
    }
    if (end < 0) {
        end = duration;
    }
    double start = end;
    if (pOutroCue) {
        const double seconds = framePosToSeconds(
                pTrack, pOutroCue->getPosition(), -1.0);
        if (seconds >= 0 && seconds < end) {
            start = seconds;
        }
    }
    return {start, end};
}

/// Intro fade-in ramp [start, end] of the track: volume 0 at start rising
/// linearly to 1 at end. Fallbacks match the Auto DJ engine: start = intro
/// start cue, else the first sound (start of the N60dBSound cue), else
/// 0:00; end = intro end cue, else start (instant full volume).
FadeRamp introRampForTrack(const TrackPointer& pTrack) {
    const double duration = trackDurationSeconds(pTrack);
    if (!pTrack) {
        return {0.0, 0.0};
    }
    const CuePointer pIntroCue = pTrack->findCueByType(mixxx::CueType::Intro);
    double start = -1.0;
    if (pIntroCue) {
        const double seconds = framePosToSeconds(
                pTrack, pIntroCue->getPosition(), -1.0);
        if (seconds >= 0 && seconds < duration) {
            start = seconds;
        }
    }
    if (start < 0) {
        const CuePointer pSoundCue =
                pTrack->findCueByType(mixxx::CueType::N60dBSound);
        if (pSoundCue) {
            const double seconds = framePosToSeconds(
                    pTrack, pSoundCue->getPosition(), -1.0);
            if (seconds >= 0 && seconds < duration) {
                start = seconds;
            }
        }
    }
    if (start < 0) {
        start = 0.0;
    }
    double end = start;
    if (pIntroCue) {
        const double seconds = framePosToSeconds(
                pTrack, pIntroCue->getEndPosition(), -1.0);
        if (seconds > start && seconds <= duration) {
            end = seconds;
        }
    }
    return {start, end};
}

/// Writes one endpoint of the track's intro or outro cue, preserving the
/// other endpoint. Mirrors the find-or-create pattern of CueControl's
/// introStartSet()/introEndSet()/outroStartSet()/outroEndSet(): a missing
/// cue is created with only the dragged endpoint set, so the other one
/// keeps resolving through the engine's fallbacks. The cue setters mark
/// the track dirty, so it is saved by TrackDAO when the TrackPointer is
/// released.
void writeCueEndpoint(const TrackPointer& pTrack,
        mixxx::CueType cueType,
        bool setStartPoint,
        double seconds) {
    if (!pTrack) {
        return;
    }
    const mixxx::audio::FramePos position = secondsToFramePos(pTrack, seconds);
    if (!position.isValid()) {
        return;
    }
    CuePointer pCue = pTrack->findCueByType(cueType);
    if (!pCue) {
        pTrack->createAndAddCue(cueType,
                Cue::kNoHotCue,
                setStartPoint ? position : mixxx::audio::kInvalidFramePos,
                setStartPoint ? mixxx::audio::kInvalidFramePos : position);
    } else if (setStartPoint) {
        pCue->setStartAndEndPosition(position, pCue->getEndPosition());
    } else {
        pCue->setStartAndEndPosition(pCue->getPosition(), position);
    }
}

/// Fetches the stored waveform summary of the track from the analysis
/// database and renders it into a full-track overview image whose X axis
/// maps linearly onto the track time.
QImage loadOverviewImage(const TrackPointer& pTrack,
        UserSettingsPointer pConfig,
        const mixxx::DbConnectionPoolPtr& pDbConnectionPool) {
    if (!pTrack || !pTrack->getId().isValid() || !pDbConnectionPool) {
        return QImage();
    }

    AnalysisDao analysisDao(pConfig);
    analysisDao.initialize(mixxx::DbConnectionPooled(pDbConnectionPool));
    const QList<AnalysisDao::AnalysisInfo> analyses =
            analysisDao.getAnalysesForTrackByType(
                    pTrack->getId(), AnalysisDao::AnalysisType::TYPE_WAVESUMMARY);
    if (analyses.isEmpty()) {
        return QImage();
    }

    const ConstWaveformPointer pWaveform = ConstWaveformPointer(
            WaveformFactory::loadWaveformFromAnalysis(analyses.first()));
    if (pWaveform.isNull()) {
        return QImage();
    }

    // The proper signal colors live on the skin's WLibrary widget which is
    // not reachable from here. Setting up from a null skin node yields the
    // documented fallback colors for the RGB overview type, so we always
    // render the RGB variant.
    WaveformSignalColors signalColors;
    SkinContext context(pConfig, QString());
    signalColors.setup(QDomNode(), context);

    return waveformOverviewRenderer::render(pWaveform,
            mixxx::OverviewType::RGB,
            signalColors,
            true /* mono, bottom-aligned */);
}

} // anonymous namespace

WTransitionOverlapView::WTransitionOverlapView(QWidget* pParent)
        : QWidget(pParent),
          m_outgoingDurationSeconds(0.0),
          m_incomingDurationSeconds(0.0),
          m_viewLeftWallSeconds(-kFramePaddingSeconds),
          m_secondsPerPixel(0.1),
          m_framePending(false),
          m_userAdjustedView(false),
          m_outgoingTrackZeroWall(0.0),
          m_incomingTrackZeroWall(0.0),
          m_outroStartSeconds(0.0),
          m_outroEndSeconds(0.0),
          m_introStartSeconds(0.0),
          m_introEndSeconds(0.0),
          m_initialOutroStartSeconds(0.0),
          m_initialOutroEndSeconds(0.0),
          m_initialIntroStartSeconds(0.0),
          m_initialIntroEndSeconds(0.0),
          m_hasOverride(false),
          m_valueSeconds(0.0),
          m_dragTarget(DragTarget::None),
          m_dragValueChanged(false),
          m_dragStartX(0.0),
          m_dragSecondsPerPixel(0.0),
          m_dragStartAnchorSeconds(0.0),
          m_dragStartIncomingZeroWall(0.0),
          m_dragStartViewLeftWall(0.0),
          m_pressIsClickCandidate(false),
          m_previewActive(false),
          m_stopButtonHovered(false) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    // Take focus on click so Esc can stop a click-initiated preview.
    setFocusPolicy(Qt::ClickFocus);
}

void WTransitionOverlapView::setTracks(TrackPointer pOutgoingTrack,
        TrackPointer pIncomingTrack,
        const QImage& outgoingOverview,
        const QImage& incomingOverview) {
    const TrackId outgoingId =
            pOutgoingTrack ? pOutgoingTrack->getId() : TrackId();
    const TrackId incomingId =
            pIncomingTrack ? pIncomingTrack->getId() : TrackId();
    // The model-reset re-fire after every live commit reloads the same
    // pair; the user's pan/zoom and the waveform anchors must survive it
    // so nothing jumps on screen. Only a genuinely different pair
    // re-anchors the waveforms and re-frames the view.
    const bool samePair = incomingId.isValid() &&
            outgoingId == m_loadedOutgoingTrackId &&
            incomingId == m_loadedIncomingTrackId;
    m_loadedOutgoingTrackId = outgoingId;
    m_loadedIncomingTrackId = incomingId;
    m_pOutgoingTrack = pOutgoingTrack;
    m_pIncomingTrack = pIncomingTrack;
    m_outgoingOverview = outgoingOverview;
    m_incomingOverview = incomingOverview;
    m_outgoingDurationSeconds = trackDurationSeconds(pOutgoingTrack);
    m_incomingDurationSeconds = trackDurationSeconds(pIncomingTrack);
    const FadeRamp outro = outroRampForTrack(pOutgoingTrack);
    const FadeRamp intro = introRampForTrack(pIncomingTrack);
    m_outroStartSeconds = outro.start;
    m_outroEndSeconds = outro.end;
    m_introStartSeconds = intro.start;
    m_introEndSeconds = intro.end;
    m_initialOutroStartSeconds = m_outroStartSeconds;
    m_initialOutroEndSeconds = m_outroEndSeconds;
    m_initialIntroStartSeconds = m_introStartSeconds;
    m_initialIntroEndSeconds = m_introEndSeconds;
    m_hasOverride = false;
    m_valueSeconds = 0.0;
    if (!samePair) {
        // Initial anchoring convention: the outgoing track's outro end at
        // wall-clock t = 0. The incoming anchor is provisional (v = 0)
        // until the following setValue() call positions it from the
        // stored override.
        m_outgoingTrackZeroWall = -m_outroEndSeconds;
        m_incomingTrackZeroWall = m_outgoingTrackZeroWall +
                m_outroEndSeconds - m_introStartSeconds;
        m_userAdjustedView = false;
        m_framePending = true;
        frameTransition();
    }
    m_dragTarget = DragTarget::None;
    m_dragValueChanged = false;
    m_pressIsClickCandidate = false;
    update();
}

void WTransitionOverlapView::setPlayheadWallSeconds(
        std::optional<double> wallSeconds) {
    if (m_playheadWallSeconds == wallSeconds) {
        return;
    }
    const std::optional<double> oldWallSeconds = m_playheadWallSeconds;
    m_playheadWallSeconds = wallSeconds;
    if (oldWallSeconds.has_value() && wallSeconds.has_value()) {
        // Only the playhead moved while the rest of the scene is static:
        // repaint just the union of the old and the new playhead columns
        // instead of the whole widget. This runs at the preview tick rate.
        // Qt clips the paintEvent to the update region automatically.
        const auto playheadColumn = [this](double wall) {
            const int x = static_cast<int>(std::floor(wallClockToX(wall)));
            // A few px of margin cover the 1 px pen plus antialiasing.
            return QRect(x - 2, 0, 5, height());
        };
        update(playheadColumn(*oldWallSeconds)
                        .united(playheadColumn(*wallSeconds)));
    } else {
        // The playhead appeared or disappeared together with other preview
        // state changes: repaint everything.
        update();
    }
}

void WTransitionOverlapView::setPreviewActive(bool active) {
    if (m_previewActive == active) {
        return;
    }
    m_previewActive = active;
    if (!active) {
        m_stopButtonHovered = false;
    }
    update();
}

QRectF WTransitionOverlapView::stopButtonRect() const {
    return QRectF(width() - kStopButtonWidth - kStopButtonMarginPx,
            kStopButtonMarginPx,
            kStopButtonWidth,
            kStopButtonHeight);
}

void WTransitionOverlapView::setValue(std::optional<double> seconds) {
    m_hasOverride = seconds.has_value();
    if (seconds.has_value()) {
        m_valueSeconds = std::clamp(
                *seconds, -kMaxTransitionSeconds, kMaxTransitionSeconds);
    } else {
        m_valueSeconds = 0.0;
    }
    // v is defined by the alignment of the two waveforms on the wall axis:
    // v = wall(outro end) - wall(intro start). Setting v explicitly
    // repositions the incoming waveform to match. After a B/C dot drag or
    // body drag commit this reproduces the anchor the drag left behind
    // (the committed v was derived from it), so nothing moves on screen.
    m_incomingTrackZeroWall = m_outgoingTrackZeroWall + m_outroEndSeconds -
            m_introStartSeconds - effectiveValue();
    if (m_framePending) {
        m_framePending = false;
        frameTransition();
    }
    update();
}

void WTransitionOverlapView::frameTransition() {
    // Frame the transition region with padding on both sides so both fade
    // ramps and the outgoing stop moment are visible.
    const double left =
            std::min(outroStartWallSeconds(), introStartWallSeconds()) -
            kFramePaddingSeconds;
    const double right =
            std::max(outroEndWallSeconds(), introEndWallSeconds()) +
            kFramePaddingSeconds;
    m_secondsPerPixel = std::clamp((right - left) / std::max(1, width()),
            kMinSecondsPerPixel,
            kMaxSecondsPerPixel);
    m_viewLeftWallSeconds = left;
}

double WTransitionOverlapView::wallClockToX(double wallSeconds) const {
    return (wallSeconds - m_viewLeftWallSeconds) / m_secondsPerPixel;
}

double WTransitionOverlapView::xToWallClock(double x) const {
    return m_viewLeftWallSeconds + x * m_secondsPerPixel;
}

QRectF WTransitionOverlapView::outgoingLaneRect() const {
    // A small band at the top is reserved for the hint text, followed by
    // the outgoing beat ruler; the incoming beat ruler takes the strip
    // below the incoming lane.
    const double top = kHintBandPx + kRulerHeightPx;
    const double laneGap = 6.0;
    const double laneHeight =
            (height() - top - kRulerHeightPx - 2.0 - laneGap) / 2.0;
    return QRectF(0, top, width(), laneHeight);
}

QRectF WTransitionOverlapView::incomingLaneRect() const {
    const QRectF outLane = outgoingLaneRect();
    return QRectF(0, outLane.bottom() + 6.0, width(), outLane.height());
}

QRectF WTransitionOverlapView::outgoingRulerRect() const {
    return QRectF(0, kHintBandPx, width(), kRulerHeightPx);
}

QRectF WTransitionOverlapView::incomingRulerRect() const {
    return QRectF(0, incomingLaneRect().bottom(), width(), kRulerHeightPx);
}

QPointF WTransitionOverlapView::outroStartHandlePos() const {
    // Handle A: fade-out begin, at full volume level.
    const QRectF lane = outgoingLaneRect();
    return QPointF(wallClockToX(outroStartWallSeconds()),
            lane.top() + kEnvelopePadPx);
}

QPointF WTransitionOverlapView::outroEndHandlePos() const {
    // Handle B: fade-out end / stop point, at zero volume level. Dragging
    // it moves the cue within the outgoing track; the waveform stays put.
    const QRectF lane = outgoingLaneRect();
    return QPointF(wallClockToX(outroEndWallSeconds()),
            lane.bottom() - kEnvelopePadPx);
}

QPointF WTransitionOverlapView::introStartHandlePos() const {
    // Handle C: audio enters at zero volume. Dragging it moves the cue
    // within the incoming track; the waveform stays put.
    const QRectF lane = incomingLaneRect();
    return QPointF(wallClockToX(introStartWallSeconds()),
            lane.bottom() - kEnvelopePadPx);
}

QPointF WTransitionOverlapView::introEndHandlePos() const {
    // Handle D: fade-in complete, at full volume level.
    const QRectF lane = incomingLaneRect();
    return QPointF(wallClockToX(introEndWallSeconds()),
            lane.top() + kEnvelopePadPx);
}

void WTransitionOverlapView::drawLane(QPainter* pPainter,
        const QRectF& lane,
        const QImage& overview,
        double durationSeconds,
        double laneOriginWallSeconds,
        const QString& emptyText) const {
    if (durationSeconds <= 0) {
        pPainter->fillRect(lane, kTrackExtentColor);
        pPainter->setPen(kHintTextColor);
        pPainter->drawText(lane, Qt::AlignCenter, emptyText);
        return;
    }

    // The track occupies the wall-clock interval
    // [laneOriginWallSeconds, laneOriginWallSeconds + duration]. Only the
    // part inside the visible window is drawn.
    const double viewRightWallSeconds = m_viewLeftWallSeconds +
            std::max(1, width()) * m_secondsPerPixel;
    const double visibleWallStart =
            std::max(m_viewLeftWallSeconds, laneOriginWallSeconds);
    const double visibleWallEnd = std::min(
            viewRightWallSeconds, laneOriginWallSeconds + durationSeconds);
    if (visibleWallEnd <= visibleWallStart) {
        return;
    }

    const double x1 = wallClockToX(visibleWallStart);
    const double x2 = wallClockToX(visibleWallEnd);
    const QRectF target(x1, lane.top(), x2 - x1, lane.height());

    if (overview.isNull()) {
        pPainter->fillRect(target, kTrackExtentColor);
        pPainter->setPen(kHintTextColor);
        pPainter->drawText(lane, Qt::AlignCenter, emptyText);
        return;
    }

    // Track time to overview image X is linear over the whole track, so we
    // can crop the visible track time range straight out of the image.
    const double trackTimeStart = visibleWallStart - laneOriginWallSeconds;
    const double trackTimeEnd = visibleWallEnd - laneOriginWallSeconds;
    const QRectF source(
            trackTimeStart / durationSeconds * overview.width(),
            0,
            (trackTimeEnd - trackTimeStart) / durationSeconds * overview.width(),
            overview.height());
    pPainter->fillRect(target, kTrackExtentColor);
    pPainter->drawImage(target, overview, source);
}

void WTransitionOverlapView::drawEnvelopes(QPainter* pPainter) const {
    // The envelopes are drawn from the cues only; the spacing value merely
    // positions the incoming lane horizontally.
    const QRectF outLane = outgoingLaneRect();
    const QRectF inLane = incomingLaneRect();
    const QPen linePen(
            m_hasOverride ? kEnvelopeColor : kEnvelopeDimmedColor, 2.0);

    const auto drawHandleDot = [&](const QPointF& center, const QColor& color) {
        pPainter->setPen(Qt::NoPen);
        pPainter->setBrush(color);
        pPainter->drawEllipse(center, kHandleRadiusPx, kHandleRadiusPx);
        pPainter->setBrush(Qt::NoBrush);
    };

    // Outgoing gain: full until the outro start (A), a linear ramp down to
    // zero at the outro end (B) where the deck stops.
    if (m_outgoingDurationSeconds > 0) {
        const QPointF a = outroStartHandlePos();
        const QPointF b = outroEndHandlePos();
        QPolygonF line;
        line << QPointF(outLane.left(), a.y())
             << a
             << b
             << QPointF(outLane.right(), b.y());
        pPainter->setPen(linePen);
        pPainter->drawPolyline(line);
        drawHandleDot(a, kOutroHandleColor);
        drawHandleDot(b, kOutroHandleColor);
    }

    // Incoming gain: zero until the intro start (C), a linear ramp up to
    // full at the intro end (D), full afterwards.
    if (m_incomingDurationSeconds > 0) {
        const QPointF c = introStartHandlePos();
        const QPointF d = introEndHandlePos();
        QPolygonF line;
        line << QPointF(inLane.left(), c.y())
             << c
             << d
             << QPointF(inLane.right(), d.y());
        pPainter->setPen(linePen);
        pPainter->drawPolyline(line);
        drawHandleDot(c, kIntroHandleColor);
        drawHandleDot(d, kIntroHandleColor);
    }
}

void WTransitionOverlapView::drawBeatRuler(QPainter* pPainter,
        const QRectF& ruler,
        const TrackPointer& pTrack,
        double trackZeroWall,
        double durationSeconds,
        double anchorTrackSeconds,
        bool countDown,
        bool ticksUp,
        BeatRulerCache* pCache) const {
    if (!pTrack || durationSeconds <= 0) {
        return;
    }
    const mixxx::BeatsPointer pBeats = pTrack->getBeats();
    if (!pBeats) {
        return;
    }
    const mixxx::audio::SampleRate sampleRate = pTrack->getSampleRate();
    if (!sampleRate.isValid()) {
        return;
    }

    // Beat 0: the beatgrid beat nearest to the transition moment of this
    // side (the outro end / the intro start). The lookup and the iterator
    // arithmetic walk the beat marker vector, so both are cached and only
    // recomputed when the beats object or the anchor changes (e.g. a cue
    // drag), not on every paint.
    if (pCache->pBeats != pBeats ||
            pCache->anchorSeconds != anchorTrackSeconds) {
        const mixxx::audio::FramePos anchorBeat = pBeats->findClosestBeat(
                mixxx::audio::FramePos(anchorTrackSeconds * sampleRate));
        if (!anchorBeat.isValid()) {
            return;
        }
        pCache->pBeats = pBeats;
        pCache->anchorSeconds = anchorTrackSeconds;
        pCache->anchorBeatPosition = anchorBeat;
        pCache->anchorIt = pBeats->iteratorFrom(anchorBeat);
        pCache->startTrackSeconds = std::numeric_limits<double>::quiet_NaN();
        pCache->startIt.reset();
    }

    // Visible wall window converted to track time, clamped to the track's
    // extent (the beatgrid extends beyond the track on both sides).
    const double viewRightWallSeconds = m_viewLeftWallSeconds +
            std::max(1, width()) * m_secondsPerPixel;
    const double trackStartSeconds =
            std::max(0.0, m_viewLeftWallSeconds - trackZeroWall);
    const double trackEndSeconds = std::min(
            durationSeconds, viewRightWallSeconds - trackZeroWall);
    if (trackEndSeconds <= trackStartSeconds) {
        return;
    }

    const mixxx::audio::FramePos endFrame(trackEndSeconds * sampleRate);
    if (!pCache->startIt.has_value() ||
            pCache->startTrackSeconds != trackStartSeconds) {
        pCache->startIt = pBeats->iteratorFrom(
                mixxx::audio::FramePos(trackStartSeconds * sampleRate));
        // Beat index relative to the anchor beat (negative before it).
        pCache->startIndex = *pCache->startIt - *pCache->anchorIt;
        pCache->startTrackSeconds = trackStartSeconds;
    }
    auto it = *pCache->startIt;
    int index = pCache->startIndex;

    // Density guard, estimated from the local beat length: thin the ticks
    // out to every 4th, 16th, 64th, ... beat while the projected tick
    // spacing stays below the minimum, so extreme zoom-out never draws
    // sub-pixel ticks; drop the labels once the labeled ticks get too
    // close. The step is capped to guard against degenerate beat lengths.
    const double beatSpacingPx =
            it.beatLengthFrames() / sampleRate / m_secondsPerPixel;
    int tickStep = 1;
    while (tickStep * beatSpacingPx < kMinBeatTickSpacingPx &&
            tickStep < std::numeric_limits<int>::max() / 4) {
        tickStep *= 4;
    }
    const bool drawLabels = std::max(4, tickStep) * beatSpacingPx >
            kMinBeatLabelSpacingPx;

    // Align the iterator to the tick step so the drawn subset stays on the
    // anchor beat's 4/16 raster.
    const int misalign = ((index % tickStep) + tickStep) % tickStep;
    if (misalign != 0) {
        it += tickStep - misalign;
        index += tickStep - misalign;
    }

    pPainter->save();
    QFont labelFont = pPainter->font();
    labelFont.setPixelSize(kRulerLabelFontPx);
    pPainter->setFont(labelFont);
    const QPen tickPen(kHintTextColor, 1.0);
    const QPen labelPen(kEnvelopeDimmedColor, 1.0);

    // Ticks hug the lane edge: they grow up from the ruler's bottom for
    // the ruler above the outgoing lane, down from its top for the ruler
    // below the incoming lane. Labels sit beside their tick.
    const double tickBase = ticksUp ? ruler.bottom() : ruler.top();
    const double tickDirection = ticksUp ? -1.0 : 1.0;
    int drawn = 0;
    while (*it <= endFrame && drawn++ < kMaxRulerTicks) {
        const double beatWall = trackZeroWall + (*it).value() / sampleRate;
        // Crisp 1 px ticks despite the painter's antialiasing.
        const double x = std::round(wallClockToX(beatWall)) + 0.5;
        const bool tall = index % 4 == 0;
        const double tickLength = tall ? kRulerTallTickPx : kRulerTickPx;
        pPainter->setPen(tickPen);
        pPainter->drawLine(QPointF(x, tickBase),
                QPointF(x, tickBase + tickDirection * tickLength));
        if (tall && drawLabels) {
            // Counting is anchored to the transition: the outgoing side
            // counts down toward beat 0 at the outro end, the incoming
            // side counts up from beat 0 at the intro start. Beats past
            // the anchor on the counted-out side get ticks only.
            const int label = countDown ? -index : index;
            if (label >= 0) {
                pPainter->setPen(labelPen);
                pPainter->drawText(
                        QRectF(x + 3.0, ruler.top(), 40.0, ruler.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        QString::number(label));
            }
        }
        it += tickStep;
        index += tickStep;
    }
    pPainter->restore();
}

QString WTransitionOverlapView::dragBubbleText() const {
    switch (m_dragTarget) {
    case DragTarget::OutroStartHandle:
        // A dot: the readout is the resulting fade-out length.
        return tr("Fade: %1 s")
                .arg(m_outroEndSeconds - m_outroStartSeconds, 0, 'f', 1);
    case DragTarget::IntroEndHandle:
        // D dot: the readout is the resulting fade-in length.
        return tr("Fade: %1 s")
                .arg(m_introEndSeconds - m_introStartSeconds, 0, 'f', 1);
    case DragTarget::OutroEndHandle:
    case DragTarget::IntroStartHandle:
    case DragTarget::IncomingBody: {
        if (m_dragTarget == DragTarget::IncomingBody && !m_dragValueChanged) {
            // Still within the click threshold: nothing is being edited.
            return QString();
        }
        // The readout is the live spacing v, phrased like the readout
        // label below the view.
        const double value = derivedValueSeconds();
        if (value > 0) {
            return tr("Overlap: %1 s").arg(value, 0, 'f', 1);
        }
        if (value < 0) {
            return tr("Gap: %1 s").arg(-value, 0, 'f', 1);
        }
        return tr("Cut");
    }
    default:
        return QString();
    }
}

void WTransitionOverlapView::drawDragBubble(QPainter* pPainter) const {
    const QString text = dragBubbleText();
    if (text.isEmpty()) {
        return;
    }
    pPainter->save();
    QFont bubbleFont = pPainter->font();
    bubbleFont.setPixelSize(kBubbleFontPx);
    pPainter->setFont(bubbleFont);
    const QFontMetricsF metrics(bubbleFont);
    const QSizeF textSize = metrics.size(Qt::TextSingleLine, text);
    // Offset up-right from the cursor, clamped inside the widget so the
    // readout stays visible near the edges.
    QRectF bubble(m_dragCursorPos.x() + kBubbleOffsetPx,
            m_dragCursorPos.y() - kBubbleOffsetPx - textSize.height() -
                    2.0 * kBubblePaddingYPx,
            textSize.width() + 2.0 * kBubblePaddingXPx,
            textSize.height() + 2.0 * kBubblePaddingYPx);
    bubble.moveLeft(std::clamp(
            bubble.left(), 0.0, std::max(0.0, width() - bubble.width())));
    bubble.moveTop(std::clamp(
            bubble.top(), 0.0, std::max(0.0, height() - bubble.height())));
    pPainter->setPen(QPen(kBubbleBorderColor, 1.0));
    pPainter->setBrush(kBubbleColor);
    pPainter->drawRoundedRect(bubble, kBubbleRadiusPx, kBubbleRadiusPx);
    pPainter->setBrush(Qt::NoBrush);
    pPainter->setPen(kHintTextColor);
    pPainter->drawText(bubble, Qt::AlignCenter, text);
    pPainter->restore();
}

void WTransitionOverlapView::paintEvent(QPaintEvent* pEvent) {
    Q_UNUSED(pEvent);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), kBackgroundColor);

    const QRectF outLane = outgoingLaneRect();
    const QRectF inLane = incomingLaneRect();
    painter.fillRect(outLane, kLaneColor);
    painter.fillRect(inLane, kLaneColor);

    drawLane(&painter,
            outLane,
            m_outgoingOverview,
            m_outgoingDurationSeconds,
            m_outgoingTrackZeroWall,
            m_pOutgoingTrack
                    ? tr("No waveform, analyze the track in the library")
                    : tr("No deck track for the outgoing side"));
    drawLane(&painter,
            inLane,
            m_incomingOverview,
            m_incomingDurationSeconds,
            m_incomingTrackZeroWall,
            tr("No waveform, analyze the track in the library"));

    // Beat rulers: the outgoing ruler counts down to beat 0 at the outro
    // end, the incoming ruler counts up from beat 0 at the intro start.
    drawBeatRuler(&painter,
            outgoingRulerRect(),
            m_pOutgoingTrack,
            m_outgoingTrackZeroWall,
            m_outgoingDurationSeconds,
            m_outroEndSeconds,
            true /* countDown */,
            true /* ticksUp */,
            &m_outgoingRulerCache);
    drawBeatRuler(&painter,
            incomingRulerRect(),
            m_pIncomingTrack,
            m_incomingTrackZeroWall,
            m_incomingDurationSeconds,
            m_introStartSeconds,
            false /* countDown */,
            false /* ticksUp */,
            &m_incomingRulerCache);

    // Shade the overlap between the intro start and the outro end, or the
    // true-silence gap between them for negative spacing. Both regions are
    // derived from the wall positions so they follow B/C dot drags live.
    const double outroEndWall = outroEndWallSeconds();
    const double introStartWall = introStartWallSeconds();
    if (outroEndWall > introStartWall) {
        const double x1 = wallClockToX(introStartWall);
        const double x2 = wallClockToX(outroEndWall);
        painter.fillRect(
                QRectF(x1, outLane.top(), x2 - x1, inLane.bottom() - outLane.top()),
                kOverlapShadeColor);
    } else if (m_hasOverride && outroEndWall < introStartWall) {
        // The wall-clock span between the outgoing stop and the incoming
        // entry: the engine inserts real silence here.
        const double x1 = wallClockToX(outroEndWall);
        const double x2 = wallClockToX(introStartWall);
        const QRectF gapRect(
                x1, outLane.top(), x2 - x1, inLane.bottom() - outLane.top());
        painter.fillRect(gapRect, kGapShadeColor);
        painter.fillRect(gapRect, QBrush(kGapHatchColor, Qt::BDiagPattern));
    }

    drawEnvelopes(&painter);

    // Preview playhead: a thin vertical line across both lanes at the
    // current wall-clock playback position.
    if (m_playheadWallSeconds.has_value()) {
        const double x = wallClockToX(*m_playheadWallSeconds);
        painter.setPen(QPen(kPlayheadColor, 1.0));
        painter.drawLine(QPointF(x, outLane.top()), QPointF(x, inLane.bottom()));
    }

    painter.setPen(kHintTextColor);
    if (!m_hasOverride) {
        painter.drawText(QRectF(0, 0, width(), kHintBandPx),
                Qt::AlignCenter,
                tr("Using global transition"));
    }

    // Stop overlay button, drawn last so it sits on top of everything.
    if (m_previewActive) {
        const QRectF button = stopButtonRect();
        painter.setPen(QPen(kStopButtonBorderColor, 1.0));
        painter.setBrush(m_stopButtonHovered ? kStopButtonHoverColor
                                             : kStopButtonColor);
        painter.drawRoundedRect(button, kStopButtonRadiusPx, kStopButtonRadiusPx);
        painter.setBrush(Qt::NoBrush);
        const QRectF icon(button.left() + 8.0,
                button.center().y() - kStopIconSizePx / 2.0,
                kStopIconSizePx,
                kStopIconSizePx);
        painter.fillRect(icon, kStopButtonTextColor);
        painter.setPen(kStopButtonTextColor);
        painter.drawText(
                QRectF(icon.right() + 5.0,
                        button.top(),
                        button.right() - icon.right() - 5.0,
                        button.height()),
                Qt::AlignVCenter | Qt::AlignLeft,
                tr("Stop"));
    }

    // Ephemeral value readout near the cursor while a drag edits the
    // spacing or a fade length; it disappears on release.
    drawDragBubble(&painter);
}

WTransitionOverlapView::DragTarget WTransitionOverlapView::hitTest(
        const QPointF& pos) const {
    // Handle dots take priority over the body drag.
    struct HandleCandidate {
        DragTarget target;
        QPointF center;
        bool enabled;
    };
    const HandleCandidate candidates[] = {
            {DragTarget::OutroStartHandle,
                    outroStartHandlePos(),
                    m_outgoingDurationSeconds > 0},
            {DragTarget::OutroEndHandle,
                    outroEndHandlePos(),
                    m_outgoingDurationSeconds > 0},
            {DragTarget::IntroStartHandle,
                    introStartHandlePos(),
                    m_incomingDurationSeconds > 0},
            {DragTarget::IntroEndHandle,
                    introEndHandlePos(),
                    m_incomingDurationSeconds > 0},
    };
    DragTarget best = DragTarget::None;
    double bestDistanceSquared = kHandleGrabRadiusPx * kHandleGrabRadiusPx;
    for (const HandleCandidate& candidate : candidates) {
        if (!candidate.enabled) {
            continue;
        }
        const QPointF delta = pos - candidate.center;
        const double distanceSquared =
                delta.x() * delta.x() + delta.y() * delta.y();
        if (distanceSquared <= bestDistanceSquared) {
            best = candidate.target;
            bestDistanceSquared = distanceSquared;
        }
    }
    if (best != DragTarget::None) {
        return best;
    }
    // The body drag (spacing edit) only applies within the horizontal span
    // where the incoming waveform actually draws; the rest of the lane is
    // pannable blank space.
    if (m_incomingDurationSeconds > 0 && incomingLaneRect().contains(pos)) {
        const double wallSeconds = xToWallClock(pos.x());
        if (wallSeconds >= m_incomingTrackZeroWall &&
                wallSeconds <=
                        m_incomingTrackZeroWall + m_incomingDurationSeconds) {
            return DragTarget::IncomingBody;
        }
    }
    return DragTarget::None;
}

void WTransitionOverlapView::updateHoverCursor(const QPointF& pos) {
    if (m_previewActive && stopButtonRect().contains(pos)) {
        setCursor(Qt::PointingHandCursor);
        return;
    }
    switch (hitTest(pos)) {
    case DragTarget::OutroStartHandle:
    case DragTarget::OutroEndHandle:
    case DragTarget::IntroStartHandle:
    case DragTarget::IntroEndHandle:
        setCursor(Qt::SizeHorCursor);
        break;
    case DragTarget::IncomingBody:
        setCursor(Qt::OpenHandCursor);
        break;
    default:
        unsetCursor();
        break;
    }
}

void WTransitionOverlapView::beginPan(const QPointF& pos) {
    m_dragTarget = DragTarget::Pan;
    m_dragValueChanged = false;
    m_dragStartX = pos.x();
    m_dragSecondsPerPixel = m_secondsPerPixel;
    m_dragStartViewLeftWall = m_viewLeftWallSeconds;
    setCursor(Qt::ClosedHandCursor);
}

void WTransitionOverlapView::mousePressEvent(QMouseEvent* pEvent) {
    if (m_dragTarget != DragTarget::None) {
        // A second button pressed while a drag is running is ignored.
        return;
    }
    if (pEvent->button() == Qt::MiddleButton) {
        // A middle-button drag pans from anywhere, also over handle dots
        // and the incoming waveform.
        m_pressIsClickCandidate = false;
        beginPan(pEvent->position());
        return;
    }
    if (pEvent->button() != Qt::LeftButton) {
        m_pressIsClickCandidate = false;
        QWidget::mousePressEvent(pEvent);
        return;
    }
    // The Stop overlay button wins over every other press target so
    // clicking it stops the preview instead of restarting it.
    if (m_previewActive && stopButtonRect().contains(pEvent->position())) {
        m_pressIsClickCandidate = false;
        emit stopRequested();
        return;
    }
    const DragTarget target = hitTest(pEvent->position());
    // A press in either lane that is not on a handle dot may turn out to
    // be a plain click, which auditions from the clicked point on release.
    m_pressPos = pEvent->position();
    m_pressIsClickCandidate =
            (target == DragTarget::None || target == DragTarget::IncomingBody) &&
            (outgoingLaneRect().contains(m_pressPos) ||
                    incomingLaneRect().contains(m_pressPos));
    if (target == DragTarget::None) {
        // Blank space (not a handle dot, not the Stop overlay, not the
        // incoming waveform) pans the view; a movement-free release still
        // auditions from the clicked point.
        beginPan(pEvent->position());
        return;
    }

    m_dragTarget = target;
    m_dragValueChanged = false;
    m_dragStartX = pEvent->position().x();
    m_dragCursorPos = pEvent->position();
    // Freeze the scale for the whole drag; wheel zoom is ignored while a
    // drag is running.
    m_dragSecondsPerPixel = m_secondsPerPixel;
    switch (target) {
    case DragTarget::OutroStartHandle:
        m_dragStartAnchorSeconds = m_outroStartSeconds;
        break;
    case DragTarget::OutroEndHandle:
        m_dragStartAnchorSeconds = m_outroEndSeconds;
        break;
    case DragTarget::IntroStartHandle:
        m_dragStartAnchorSeconds = m_introStartSeconds;
        break;
    case DragTarget::IntroEndHandle:
        m_dragStartAnchorSeconds = m_introEndSeconds;
        break;
    default:
        break;
    }

    if (target == DragTarget::IncomingBody) {
        m_dragStartIncomingZeroWall = m_incomingTrackZeroWall;
        setCursor(Qt::ClosedHandCursor);
        // Creating an override for a fresh grab is deferred to the first
        // move past the click threshold, so a plain click stays a click
        // (audition) instead of becoming an edit.
    }
    // Show the drag readout bubble right away for handle drags.
    update();
}

void WTransitionOverlapView::mouseMoveEvent(QMouseEvent* pEvent) {
    if (m_dragTarget == DragTarget::None) {
        const bool stopHovered = m_previewActive &&
                stopButtonRect().contains(pEvent->position());
        if (stopHovered != m_stopButtonHovered) {
            m_stopButtonHovered = stopHovered;
            update();
        }
        updateHoverCursor(pEvent->position());
        return;
    }

    // The drag readout bubble follows the cursor.
    m_dragCursorPos = pEvent->position();

    const double deltaSeconds =
            (pEvent->position().x() - m_dragStartX) * m_dragSecondsPerPixel;
    // A dragged B (outro end) or C (intro start) dot changes the derived
    // spacing v = wall(outro end) - wall(intro start) live; once the
    // endpoint has moved past the wiggle threshold, the drag becomes a
    // value edit that is committed (cue and v together) on release.
    const auto updateDerivedValue = [this](double current, double initial) {
        if (!m_dragValueChanged &&
                std::abs(current - initial) <= kMinAnchorMoveSeconds) {
            return;
        }
        m_dragValueChanged = true;
        const bool overrideCreated = !m_hasOverride;
        m_hasOverride = true;
        const double value = std::clamp(derivedValueSeconds(),
                -kMaxTransitionSeconds,
                kMaxTransitionSeconds);
        if (overrideCreated || value != m_valueSeconds) {
            m_valueSeconds = value;
            emit valueEdited(m_valueSeconds);
        }
    };
    switch (m_dragTarget) {
    case DragTarget::OutroStartHandle: {
        if (m_outgoingDurationSeconds <= 0) {
            break;
        }
        // The fade-out begin cannot cross its end or leave the track.
        m_outroStartSeconds = std::clamp(
                m_dragStartAnchorSeconds + deltaSeconds,
                0.0,
                m_outroEndSeconds);
        update();
        break;
    }
    case DragTarget::OutroEndHandle: {
        if (m_outgoingDurationSeconds <= 0) {
            break;
        }
        // The stop point cannot cross the fade-out begin or leave the
        // track. Only the cue moves; the waveform anchors stay put.
        m_outroEndSeconds = std::clamp(
                m_dragStartAnchorSeconds + deltaSeconds,
                m_outroStartSeconds,
                m_outgoingDurationSeconds);
        updateDerivedValue(m_outroEndSeconds, m_initialOutroEndSeconds);
        update();
        break;
    }
    case DragTarget::IntroStartHandle: {
        if (m_incomingDurationSeconds <= 0) {
            break;
        }
        // The fade-in begin cannot cross its end or leave the track. Only
        // the cue moves; the waveform anchors stay put.
        m_introStartSeconds = std::clamp(
                m_dragStartAnchorSeconds + deltaSeconds,
                0.0,
                m_introEndSeconds);
        updateDerivedValue(m_introStartSeconds, m_initialIntroStartSeconds);
        update();
        break;
    }
    case DragTarget::IntroEndHandle: {
        if (m_incomingDurationSeconds <= 0) {
            break;
        }
        // The fade-in end cannot cross its begin or leave the track.
        m_introEndSeconds = std::clamp(
                m_dragStartAnchorSeconds + deltaSeconds,
                m_introStartSeconds,
                m_incomingDurationSeconds);
        update();
        break;
    }
    case DragTarget::IncomingBody: {
        if (!m_dragValueChanged &&
                std::abs(pEvent->position().x() - m_dragStartX) <
                        kClickDragThresholdPx) {
            // Still within the click threshold: keep this a potential
            // click, do not touch anything yet.
            break;
        }
        // Slide the incoming waveform under the cursor; v is derived from
        // the alignment. The anchor is clamped so the derived v stays
        // within the storable range.
        const double buttAnchorWall = m_outgoingTrackZeroWall +
                m_outroEndSeconds - m_introStartSeconds;
        m_incomingTrackZeroWall = std::clamp(
                m_dragStartIncomingZeroWall + deltaSeconds,
                buttAnchorWall - kMaxTransitionSeconds,
                buttAnchorWall + kMaxTransitionSeconds);
        const double value = derivedValueSeconds();
        if (!m_dragValueChanged || !m_hasOverride || value != m_valueSeconds) {
            // A fresh grab creates an override (starting from the neutral
            // value the dimmed preview shows) on the first real move.
            m_hasOverride = true;
            m_valueSeconds = value;
            m_dragValueChanged = true;
            emit valueEdited(m_valueSeconds);
        }
        update();
        break;
    }
    case DragTarget::Pan: {
        // Panning changes only the view transform, never any data.
        m_viewLeftWallSeconds = m_dragStartViewLeftWall -
                (pEvent->position().x() - m_dragStartX) * m_dragSecondsPerPixel;
        m_userAdjustedView = true;
        update();
        break;
    }
    default:
        break;
    }
}

void WTransitionOverlapView::mouseReleaseEvent(QMouseEvent* pEvent) {
    if (m_dragTarget == DragTarget::None) {
        // A movement-free press+release in a lane (e.g. in the outgoing
        // lane, which has no drag target) auditions from that point.
        maybeEmitAuditionClick(pEvent);
        QWidget::mouseReleaseEvent(pEvent);
        return;
    }
    const DragTarget target = m_dragTarget;
    m_dragTarget = DragTarget::None;
    const auto anchorMoved = [](double current, double initial) {
        return std::abs(current - initial) > kMinAnchorMoveSeconds;
    };
    switch (target) {
    case DragTarget::OutroStartHandle:
        if (anchorMoved(m_outroStartSeconds, m_initialOutroStartSeconds)) {
            m_initialOutroStartSeconds = m_outroStartSeconds;
            emit outroStartCommitted(m_outroStartSeconds);
        }
        break;
    case DragTarget::OutroEndHandle:
        if (m_dragValueChanged) {
            // The outro end enters the derived v, so the cue endpoint and
            // the new v are committed together.
            // NOTE: the committed value is persisted by the editor, which
            // resets the model and re-enters setTracks()/setValue() before
            // the emit returns. Do not touch drag state afterwards.
            const double cueSeconds = m_outroEndSeconds;
            const double value = m_valueSeconds;
            m_initialOutroEndSeconds = m_outroEndSeconds;
            emit outroEndCommitted(cueSeconds);
            emit valueCommitted(value);
        }
        break;
    case DragTarget::IntroStartHandle:
        if (m_dragValueChanged) {
            // The intro start enters the derived v, so the cue endpoint
            // and the new v are committed together (see the outro end
            // case for the re-entrancy note).
            const double cueSeconds = m_introStartSeconds;
            const double value = m_valueSeconds;
            m_initialIntroStartSeconds = m_introStartSeconds;
            emit introStartCommitted(cueSeconds);
            emit valueCommitted(value);
        }
        break;
    case DragTarget::IntroEndHandle:
        if (anchorMoved(m_introEndSeconds, m_initialIntroEndSeconds)) {
            m_initialIntroEndSeconds = m_introEndSeconds;
            emit introEndCommitted(m_introEndSeconds);
        }
        break;
    case DragTarget::IncomingBody:
        if (m_dragValueChanged) {
            // NOTE: the committed value is persisted by the editor, which
            // resets the model and re-enters setTracks()/setValue() before
            // this emit returns. Do not touch drag state afterwards.
            emit valueCommitted(m_valueSeconds);
        } else {
            // A body grab that never changed the value is a plain click.
            maybeEmitAuditionClick(pEvent);
        }
        break;
    case DragTarget::Pan:
        // Panning edits nothing; a movement-free release on pannable
        // space is a plain click (audition).
        maybeEmitAuditionClick(pEvent);
        break;
    default:
        break;
    }
    updateHoverCursor(pEvent->position());
}

void WTransitionOverlapView::maybeEmitAuditionClick(QMouseEvent* pEvent) {
    if (!m_pressIsClickCandidate || pEvent->button() != Qt::LeftButton) {
        return;
    }
    m_pressIsClickCandidate = false;
    if ((pEvent->position() - m_pressPos).manhattanLength() >=
            kClickDragThresholdPx) {
        return;
    }
    emit auditionRequested(xToWallClock(pEvent->position().x()));
}

void WTransitionOverlapView::wheelEvent(QWheelEvent* pEvent) {
    if (m_dragTarget != DragTarget::None) {
        // Rescaling mid-drag would make the dragged item run away from
        // the cursor (drags freeze their scale at press time).
        pEvent->accept();
        return;
    }
    const double deltaY = pEvent->angleDelta().y();
    if (deltaY == 0) {
        QWidget::wheelEvent(pEvent);
        return;
    }
    // Zoom around the cursor: the wall-clock time under the cursor stays
    // under the cursor. angleDelta is in 1/8 degree units, one notch step
    // is 15 degrees = 120 units; trackpads deliver fractional steps.
    const double factor = std::pow(kZoomStepFactor, deltaY / 120.0);
    const double x = pEvent->position().x();
    const double wallAtCursor = xToWallClock(x);
    m_secondsPerPixel = std::clamp(m_secondsPerPixel / factor,
            kMinSecondsPerPixel,
            kMaxSecondsPerPixel);
    m_viewLeftWallSeconds = wallAtCursor - x * m_secondsPerPixel;
    m_userAdjustedView = true;
    pEvent->accept();
    update();
}

void WTransitionOverlapView::resizeEvent(QResizeEvent* pEvent) {
    const int oldWidth = pEvent->oldSize().width();
    if (width() > 0 && oldWidth != width()) {
        if (oldWidth > 0) {
            // Keep the visible wall-clock window across resizes.
            m_secondsPerPixel = std::clamp(
                    m_secondsPerPixel * oldWidth / width(),
                    kMinSecondsPerPixel,
                    kMaxSecondsPerPixel);
        } else if (!m_userAdjustedView &&
                (m_outgoingDurationSeconds > 0 ||
                        m_incomingDurationSeconds > 0)) {
            // First layout after tracks were framed at an unknown size.
            frameTransition();
        }
    }
    QWidget::resizeEvent(pEvent);
}

void WTransitionOverlapView::leaveEvent(QEvent* pEvent) {
    if (m_dragTarget == DragTarget::None) {
        unsetCursor();
    }
    if (m_stopButtonHovered) {
        m_stopButtonHovered = false;
        update();
    }
    QWidget::leaveEvent(pEvent);
}

void WTransitionOverlapView::keyPressEvent(QKeyEvent* pEvent) {
    if (m_previewActive && pEvent->key() == Qt::Key_Escape) {
        emit stopRequested();
        return;
    }
    // Do not swallow Esc (or anything else) while no preview is active.
    QWidget::keyPressEvent(pEvent);
}

WTransitionEditor::WTransitionEditor(QWidget* pParent,
        UserSettingsPointer pConfig,
        Library* pLibrary,
        PlayerManager* pPlayerManager)
        : QWidget(pParent),
          WBaseWidget(this),
          m_pConfig(pConfig),
          m_pLibrary(pLibrary),
          m_pPlayerManager(pPlayerManager),
          m_pModel(pLibrary ? pLibrary->autoDJTableModel() : nullptr),
          m_row(-1),
          m_pRowLoadTimer(nullptr),
          m_pendingRow(-1),
          m_previewState(PreviewState::Inactive),
          m_previewGeneration(0),
          m_previewPendingLoads(0),
          m_previewHasOutgoing(false),
          m_previewWallStartSeconds(0.0),
          m_previewViewWallOffsetSeconds(0.0),
          m_previewOutgoingStartSeconds(0.0),
          m_previewOutroStartElapsed(0.0),
          m_previewOutroEndElapsed(0.0),
          m_previewIncomingSeekSeconds(0.0),
          m_previewIncomingStartElapsed(0.0),
          m_previewIntroStartElapsed(0.0),
          m_previewIntroEndElapsed(0.0),
          m_previewEndElapsed(0.0),
          m_previewIncomingStarted(false),
          m_previewOutgoingStopped(false) {
    m_pHintLabel = new QLabel(tr("The Auto DJ queue is empty"), this);
    m_pHintLabel->setAlignment(Qt::AlignCenter);
    m_pHintLabel->setStyleSheet(QStringLiteral("QLabel { color: #aaa; }"));

    m_pEditorPage = new QWidget(this);
    m_pView = new WTransitionOverlapView(m_pEditorPage);
    m_pReadoutLabel = new QLabel(m_pEditorPage);
    m_pValueSpinBox = new QDoubleSpinBox(m_pEditorPage);
    m_pValueSpinBox->setRange(-kMaxTransitionSeconds, kMaxTransitionSeconds);
    m_pValueSpinBox->setSingleStep(0.5);
    m_pValueSpinBox->setDecimals(1);
    m_pValueSpinBox->setSuffix(tr(" s"));
    m_pSetButton = new QPushButton(tr("Set"), m_pEditorPage);
    m_pUseDefaultButton = new QPushButton(tr("Use Default"), m_pEditorPage);
    m_pPreviewButton = new QPushButton(tr("Preview"), m_pEditorPage);
    m_pPreviewButton->setEnabled(m_pPlayerManager != nullptr);
    // Checked while a preview is active so the button is visually distinct
    // when it reads "Stop". The checked state is driven programmatically
    // by startPreviewAt()/stopPreview().
    m_pPreviewButton->setCheckable(true);

    m_pPreviewTimer = new QTimer(this);
    m_pPreviewTimer->setInterval(kPreviewTickIntervalMs);

    m_pRowLoadTimer = new QTimer(this);
    m_pRowLoadTimer->setSingleShot(true);
    m_pRowLoadTimer->setInterval(kQueueRowLoadDelayMs);
    connect(m_pRowLoadTimer,
            &QTimer::timeout,
            this,
            &WTransitionEditor::loadPendingQueueRow);

    auto* pControlRow = new QWidget(m_pEditorPage);
    auto* pBottomRow = new QHBoxLayout(pControlRow);
    pBottomRow->setContentsMargins(2, 2, 2, 2);
    pBottomRow->addWidget(m_pReadoutLabel, 1);
    pBottomRow->addWidget(m_pValueSpinBox);
    pBottomRow->addWidget(m_pSetButton);
    pBottomRow->addWidget(m_pUseDefaultButton);
    pBottomRow->addWidget(m_pPreviewButton);
    // The control row always keeps exactly its natural height; when the
    // skin grants little vertical space, the overlap view absorbs the
    // shortfall instead of the controls getting squeezed or clipped.
    pControlRow->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    auto* pEditorLayout = new QVBoxLayout(m_pEditorPage);
    pEditorLayout->setContentsMargins(0, 0, 0, 0);
    pEditorLayout->setSpacing(2);
    pEditorLayout->addWidget(m_pView, 1);
    pEditorLayout->addWidget(pControlRow);

    m_pStack = new QStackedLayout(this);
    m_pStack->setContentsMargins(0, 0, 0, 0);
    m_pStack->addWidget(m_pHintLabel);
    m_pStack->addWidget(m_pEditorPage);

    connect(m_pValueSpinBox,
            QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this,
            &WTransitionEditor::slotSpinBoxValueChanged);
    connect(m_pValueSpinBox,
            &QDoubleSpinBox::editingFinished,
            this,
            &WTransitionEditor::slotSpinBoxEditingFinished);
    connect(m_pView,
            &WTransitionOverlapView::valueEdited,
            this,
            &WTransitionEditor::slotViewValueEdited);
    connect(m_pView,
            &WTransitionOverlapView::valueCommitted,
            this,
            &WTransitionEditor::slotViewValueCommitted);
    connect(m_pView,
            &WTransitionOverlapView::outroStartCommitted,
            this,
            &WTransitionEditor::slotOutroStartCommitted);
    connect(m_pView,
            &WTransitionOverlapView::outroEndCommitted,
            this,
            &WTransitionEditor::slotOutroEndCommitted);
    connect(m_pView,
            &WTransitionOverlapView::introStartCommitted,
            this,
            &WTransitionEditor::slotIntroStartCommitted);
    connect(m_pView,
            &WTransitionOverlapView::introEndCommitted,
            this,
            &WTransitionEditor::slotIntroEndCommitted);
    connect(m_pView,
            &WTransitionOverlapView::auditionRequested,
            this,
            &WTransitionEditor::slotAuditionRequested);
    connect(m_pView,
            &WTransitionOverlapView::stopRequested,
            this,
            &WTransitionEditor::stopPreview);
    connect(m_pSetButton,
            &QPushButton::clicked,
            this,
            &WTransitionEditor::slotSetOverrideClicked);
    connect(m_pUseDefaultButton,
            &QPushButton::clicked,
            this,
            &WTransitionEditor::slotUseDefaultClicked);
    connect(m_pPreviewButton,
            &QPushButton::clicked,
            this,
            &WTransitionEditor::slotPreviewClicked);
    connect(m_pPreviewTimer,
            &QTimer::timeout,
            this,
            &WTransitionEditor::slotPreviewTick);

    setQueueRow(-1);
}

WTransitionEditor::~WTransitionEditor() {
    // The timer is a child of this widget and dies with it, but stop it
    // explicitly so a pending deferred row load can never fire mid-teardown.
    m_pRowLoadTimer->stop();
    stopPreview();
}

void WTransitionEditor::hideEvent(QHideEvent* pEvent) {
    stopPreview();
    QWidget::hideEvent(pEvent);
}

void WTransitionEditor::keyPressEvent(QKeyEvent* pEvent) {
    if (m_previewState != PreviewState::Inactive &&
            pEvent->key() == Qt::Key_Escape) {
        stopPreview();
        return;
    }
    // Do not swallow Esc (or anything else) while no preview is active.
    QWidget::keyPressEvent(pEvent);
}

void WTransitionEditor::setQueueRow(int row) {
    const int rowCount = m_pModel ? m_pModel->rowCount() : 0;
    if (rowCount <= 0) {
        // The queue is truly empty (or there is no model at all): only now
        // does the editor fall back to the placeholder.
        m_pRowLoadTimer->stop();
        stopPreview();
        m_row = -1;
        m_pOutgoingTrack.reset();
        m_pIncomingTrack.reset();
        m_outgoingOverview = QImage();
        m_incomingOverview = QImage();
        m_pStack->setCurrentWidget(m_pHintLabel);
        return;
    }
    if (row < 0) {
        if (m_row >= 0 || m_pRowLoadTimer->isActive()) {
            // A transient selection clear while the queue still has rows:
            // keep the last-rendered (or already requested) entry instead
            // of blanking the editor.
            return;
        }
        // Nothing rendered yet but the queue has rows: never show an empty
        // editor, fall back to the first entry.
        row = 0;
    }
    row = std::min(row, rowCount - 1);

    // Any (re)load request invalidates a running preview.
    stopPreview();
    // Coalesce rapid row changes (held arrow keys in the queue): the
    // synchronous track fetch and waveform render are deferred through the
    // single-shot timer, which restarts on every change and fires once
    // with the latest requested row. The whole content swap is deferred,
    // so the previously rendered entry keeps painting consistently (its
    // waveforms together with its envelope data) in the gap.
    m_pendingRow = row;
    m_pRowLoadTimer->start();
}

void WTransitionEditor::loadPendingQueueRow() {
    const int rowCount = m_pModel ? m_pModel->rowCount() : 0;
    if (rowCount <= 0) {
        // The queue emptied while the load was pending.
        setQueueRow(-1);
        return;
    }
    // The queue may have shrunk while the load was pending; a preview may
    // also have been started from the still-rendered previous entry.
    const int row = std::min(m_pendingRow, rowCount - 1);
    stopPreview();
    m_row = row;
    const TrackPointer pIncoming = m_pModel->getTrack(m_pModel->index(row, 0));
    TrackPointer pOutgoing;
    if (row >= 1) {
        pOutgoing = m_pModel->getTrack(m_pModel->index(row - 1, 0));
    } else {
        // The first queue entry transitions in from whatever is currently
        // loaded and playing on the Auto DJ decks, not from a queue entry.
        pOutgoing = resolveDeckOutgoingTrack();
    }

    // Compute both images before overwriting the members the cache lookup
    // reads. Loading is synchronous, so reuse rendered overviews when the
    // pair stays the same or shifts by one row.
    const QImage outgoingOverview = cachedOverviewFor(pOutgoing);
    const QImage incomingOverview = cachedOverviewFor(pIncoming);
    m_pOutgoingTrack = pOutgoing;
    m_pIncomingTrack = pIncoming;
    m_outgoingOverview = outgoingOverview;
    m_incomingOverview = incomingOverview;

    m_pView->setTracks(pOutgoing, pIncoming, outgoingOverview, incomingOverview);

    const std::optional<double> value = m_pModel->getTransitionTimeForRow(row);
    m_pView->setValue(value);
    if (value.has_value()) {
        showOverrideState(*value);
    } else {
        showDefaultState();
    }
    m_pStack->setCurrentWidget(m_pEditorPage);
}

TrackPointer WTransitionEditor::resolveDeckOutgoingTrack() const {
    if (!m_pPlayerManager) {
        return TrackPointer();
    }
    TrackPointer loadedTracks[2];
    bool playing[2] = {false, false};
    int playingCount = 0;
    for (int i = 0; i < 2; ++i) {
        const QString group = PlayerManager::groupForDeck(i);
        BaseTrackPlayer* pPlayer = m_pPlayerManager->getPlayer(group);
        if (!pPlayer) {
            continue;
        }
        loadedTracks[i] = pPlayer->getLoadedTrack();
        playing[i] = ControlObject::get(
                             ConfigKey(group, QStringLiteral("play"))) > 0.0;
        if (playing[i]) {
            playingCount++;
        }
    }
    if (playingCount == 1) {
        return playing[0] ? loadedTracks[0] : loadedTracks[1];
    }
    // None or both decks are playing: fall back to the deck with a loaded
    // track if that is unambiguous, otherwise there is no outgoing track.
    if (loadedTracks[0] && !loadedTracks[1]) {
        return loadedTracks[0];
    }
    if (loadedTracks[1] && !loadedTracks[0]) {
        return loadedTracks[1];
    }
    return TrackPointer();
}

QImage WTransitionEditor::cachedOverviewFor(const TrackPointer& pTrack) const {
    if (!pTrack) {
        return QImage();
    }
    // Only reuse non-null images so a track analyzed in the meantime gets
    // its overview loaded on the next selection change.
    if (m_pOutgoingTrack && m_pOutgoingTrack->getId() == pTrack->getId() &&
            !m_outgoingOverview.isNull()) {
        return m_outgoingOverview;
    }
    if (m_pIncomingTrack && m_pIncomingTrack->getId() == pTrack->getId() &&
            !m_incomingOverview.isNull()) {
        return m_incomingOverview;
    }
    return loadOverviewImage(pTrack,
            m_pConfig,
            m_pLibrary ? m_pLibrary->dbConnectionPool() : nullptr);
}

void WTransitionEditor::showDefaultState() {
    m_pReadoutLabel->setText(tr("Default (global)"));
    m_pValueSpinBox->blockSignals(true);
    // A space as special value text blanks the spin box while it shows the
    // minimum; the box is disabled so the bogus minimum is never committed.
    m_pValueSpinBox->setSpecialValueText(QStringLiteral(" "));
    m_pValueSpinBox->setValue(m_pValueSpinBox->minimum());
    m_pValueSpinBox->blockSignals(false);
    m_pValueSpinBox->setEnabled(false);
    m_pSetButton->setVisible(true);
    m_pUseDefaultButton->setEnabled(false);
}

void WTransitionEditor::showOverrideState(double value) {
    m_pValueSpinBox->blockSignals(true);
    m_pValueSpinBox->setSpecialValueText(QString());
    m_pValueSpinBox->setValue(value);
    m_pValueSpinBox->blockSignals(false);
    m_pValueSpinBox->setEnabled(true);
    m_pSetButton->setVisible(false);
    m_pUseDefaultButton->setEnabled(true);
    updateReadout();
}

void WTransitionEditor::updateReadout() {
    const std::optional<double> value = m_pView->value();
    if (!value.has_value()) {
        m_pReadoutLabel->setText(tr("Default (global)"));
    } else if (*value > 0) {
        m_pReadoutLabel->setText(
                tr("Overlap: %1 s").arg(*value, 0, 'f', 1));
    } else if (*value < 0) {
        m_pReadoutLabel->setText(
                tr("Gap: %1 s").arg(-*value, 0, 'f', 1));
    } else {
        m_pReadoutLabel->setText(tr("Cut"));
    }
}

void WTransitionEditor::persistValue(std::optional<double> seconds) {
    if (!m_pModel || m_row < 0) {
        return;
    }
    // This resets the model. The queue panel restores its selection on the
    // reset, which synchronously re-fires setQueueRow() for this row.
    m_pModel->setTransitionTimeForRow(m_row, seconds);
}

void WTransitionEditor::slotSpinBoxValueChanged(double value) {
    if (!m_pValueSpinBox->isEnabled()) {
        return;
    }
    stopPreview();
    m_pView->setValue(value);
    updateReadout();
}

void WTransitionEditor::slotSpinBoxEditingFinished() {
    if (!m_pValueSpinBox->isEnabled() || !m_pModel || m_row < 0) {
        return;
    }
    const double value = m_pValueSpinBox->value();
    const std::optional<double> stored = m_pModel->getTransitionTimeForRow(m_row);
    if (stored.has_value() && *stored == value) {
        // Avoid a pointless model reset, e.g. on a mere focus-out.
        return;
    }
    persistValue(value);
}

void WTransitionEditor::slotViewValueEdited(double value) {
    stopPreview();
    showOverrideState(value);
}

void WTransitionEditor::slotViewValueCommitted(double value) {
    persistValue(value);
}

void WTransitionEditor::slotOutroStartCommitted(double seconds) {
    stopPreview();
    writeCueEndpoint(m_pOutgoingTrack, mixxx::CueType::Outro, true, seconds);
}

void WTransitionEditor::slotOutroEndCommitted(double seconds) {
    stopPreview();
    writeCueEndpoint(m_pOutgoingTrack, mixxx::CueType::Outro, false, seconds);
}

void WTransitionEditor::slotIntroStartCommitted(double seconds) {
    stopPreview();
    writeCueEndpoint(m_pIncomingTrack, mixxx::CueType::Intro, true, seconds);
}

void WTransitionEditor::slotIntroEndCommitted(double seconds) {
    stopPreview();
    writeCueEndpoint(m_pIncomingTrack, mixxx::CueType::Intro, false, seconds);
}

void WTransitionEditor::slotSetOverrideClicked() {
    if (m_row < 0) {
        return;
    }
    // Create an override at the neutral cut value; the user tunes it from
    // there with the spin box or by dragging the incoming lane.
    m_pView->setValue(0.0);
    showOverrideState(0.0);
    persistValue(0.0);
}

void WTransitionEditor::slotUseDefaultClicked() {
    if (m_row < 0) {
        return;
    }
    m_pView->setValue(std::nullopt);
    showDefaultState();
    persistValue(std::nullopt);
}

void WTransitionEditor::slotPreviewClicked() {
    if (m_previewState != PreviewState::Inactive) {
        stopPreview();
        return;
    }
    startPreviewAt(defaultPreviewWallStart());
}

void WTransitionEditor::slotAuditionRequested(double wallSeconds) {
    // A click in the view (re)starts the preview from the clicked point,
    // also while a preview is already playing. The click arrives on the
    // view's wall axis; the preview axis pins t = 0 at the outgoing
    // track's outro end.
    startPreviewAt(wallSeconds - m_pView->outroEndWallSeconds());
}

double WTransitionEditor::previewTransitionValue() const {
    const std::optional<double> value = m_pView->value();
    if (value.has_value()) {
        return *value;
    }
    // No override: preview the global transition time AutoDJ would use.
    if (m_pConfig) {
        const QString transition = m_pConfig->getValueString(
                ConfigKey(kAutoDjPreferenceGroup, kTransitionPreferenceName));
        if (!transition.isEmpty()) {
            bool ok = false;
            const double seconds = transition.toDouble(&ok);
            if (ok) {
                return seconds;
            }
        }
    }
    return kTransitionPreferenceDefault;
}

void WTransitionEditor::ensurePreviewDeckControls() {
    for (int i = 0; i < 2; ++i) {
        PreviewDeckControls& deck = m_previewDeckControls[i];
        if (deck.pPlay) {
            continue;
        }
        const QString group = PlayerManager::groupForPreviewDeck(i);
        deck.pPlay = new ControlProxy(group, QStringLiteral("play"), this);
        deck.pPlayPosition = new ControlProxy(
                group, QStringLiteral("playposition"), this);
        deck.pPregain = new ControlProxy(group, QStringLiteral("pregain"), this);
        deck.pVolume = new ControlProxy(group, QStringLiteral("volume"), this);
        deck.pPfl = new ControlProxy(group, QStringLiteral("pfl"), this);
    }
}

void WTransitionEditor::seekPreviewDeck(const PreviewDeckControls& deck,
        double seconds,
        double durationSeconds) {
    if (durationSeconds <= 0) {
        // Without a known duration seconds cannot be mapped onto the 0..1
        // playposition scale; the deck simply plays from its load position.
        return;
    }
    deck.pPlayPosition->set(std::clamp(seconds / durationSeconds, 0.0, 1.0));
}

double WTransitionEditor::previewOutgoingVolumeAt(double elapsed) const {
    if (elapsed >= m_previewOutroEndElapsed) {
        return 0.0;
    }
    if (elapsed <= m_previewOutroStartElapsed) {
        return 1.0;
    }
    return 1.0 -
            (elapsed - m_previewOutroStartElapsed) /
            (m_previewOutroEndElapsed - m_previewOutroStartElapsed);
}

double WTransitionEditor::previewIncomingVolumeAt(double elapsed) const {
    if (elapsed >= m_previewIntroEndElapsed) {
        return 1.0;
    }
    if (elapsed <= m_previewIntroStartElapsed) {
        return 0.0;
    }
    return (elapsed - m_previewIntroStartElapsed) /
            (m_previewIntroEndElapsed - m_previewIntroStartElapsed);
}

double WTransitionEditor::defaultPreviewWallStart() const {
    const double v = previewTransitionValue();
    if (m_pOutgoingTrack && trackDurationSeconds(m_pOutgoingTrack) > 0) {
        // Lead in before the first interesting moment: the earlier of the
        // fade-out begin and the incoming track's entry (for an overlap).
        const FadeRamp outro = outroRampForTrack(m_pOutgoingTrack);
        return std::min(outro.start - outro.end, -std::max(v, 0.0)) -
                kPreviewLeadInSeconds;
    }
    // Intro-only preview: lead in before the incoming track's entry, but
    // never further back than its own start.
    const FadeRamp intro = introRampForTrack(m_pIncomingTrack);
    return -v - std::min(kPreviewLeadInSeconds, intro.start);
}

void WTransitionEditor::startPreviewAt(double wallStartSeconds) {
    // A restart (e.g. a click while a preview is playing) stops the
    // running session first, which also invalidates in-flight loads.
    stopPreview();
    if (!m_pPlayerManager || !m_pIncomingTrack || m_row < 0) {
        return;
    }

    // The playhead is drawn on the view's wall axis, where the outro end
    // may sit anywhere after dot drags; snapshot the axis offset now. Any
    // edit that could move it stops the preview.
    m_previewViewWallOffsetSeconds = m_pView->outroEndWallSeconds();

    // Create the preview decks on first use only, so users who never
    // preview do not pay for two extra engine channels.
    while (m_pPlayerManager->numberOfPreviewDecks() < 2) {
        m_pPlayerManager->addPreviewDeck();
    }
    ensurePreviewDeckControls();

    BaseTrackPlayer* pIncomingPlayer = m_pPlayerManager->getPlayer(
            PlayerManager::groupForPreviewDeck(1));
    if (!pIncomingPlayer) {
        return;
    }
    BaseTrackPlayer* pOutgoingPlayer = m_pPlayerManager->getPlayer(
            PlayerManager::groupForPreviewDeck(0));

    // Snapshot the timeline now. The ramps are recomputed from the cues,
    // which the commit slots keep in sync with the view; any later edit
    // stops the preview anyway. A loaded outgoing track without a known
    // duration cannot be positioned, treat it like the "no outgoing track"
    // case of queue row 0.
    //
    // The preview mirrors the engine on the wall-clock axis (t = 0 at the
    // outgoing track's outro end): the outgoing deck's volume follows its
    // outro ramp and the deck stops at t = 0; the incoming deck enters at
    // t = -v with its volume following the intro ramp. A negative v is a
    // real silence gap: the incoming deck is not started until the gap has
    // elapsed. wallStartSeconds is the point on that axis where playback
    // begins; "elapsed" is wall-clock time since then.
    const double outgoingDuration = trackDurationSeconds(m_pOutgoingTrack);
    const bool hasOutgoing = m_pOutgoingTrack && pOutgoingPlayer && outgoingDuration > 0;
    const double v = previewTransitionValue();
    const FadeRamp intro = introRampForTrack(m_pIncomingTrack);

    // The outgoing deck only takes part when playback starts before its
    // stop moment at t = 0.
    m_previewHasOutgoing = hasOutgoing && wallStartSeconds < 0;
    m_previewIncomingStarted = false;
    m_previewOutgoingStopped = false;
    if (m_previewHasOutgoing) {
        const FadeRamp outro = outroRampForTrack(m_pOutgoingTrack);
        // The outgoing track cannot be seeked before its own start.
        wallStartSeconds = std::max(wallStartSeconds, -outro.end);
        m_previewOutgoingStartSeconds = outro.end + wallStartSeconds;
        m_previewOutroStartElapsed =
                (outro.start - outro.end) - wallStartSeconds;
        m_previewOutroEndElapsed = -wallStartSeconds;
    } else {
        m_previewOutgoingStartSeconds = 0.0;
        m_previewOutroStartElapsed = 0.0;
        m_previewOutroEndElapsed = 0.0;
    }
    // The incoming track's intro start lands at wall-clock -v.
    const double incomingEnterElapsed = -v - wallStartSeconds;
    if (incomingEnterElapsed <= 0) {
        // The entry moment is already due: start immediately, seeked into
        // (or past) the intro ramp.
        m_previewIncomingStartElapsed = 0.0;
        m_previewIncomingSeekSeconds = intro.start - incomingEnterElapsed;
    } else {
        // Start after the remaining wait; for a gap this is real silence,
        // like the engine's delayed start.
        m_previewIncomingStartElapsed = incomingEnterElapsed;
        m_previewIncomingSeekSeconds = intro.start;
    }
    m_previewIntroStartElapsed = incomingEnterElapsed;
    m_previewIntroEndElapsed = incomingEnterElapsed + (intro.end - intro.start);
    // Auto-stop once both ramps have completed; a start beyond the ramps
    // still gets the full tail.
    m_previewEndElapsed = std::max({
                                  m_previewHasOutgoing ? m_previewOutroEndElapsed : 0.0,
                                  m_previewIntroEndElapsed,
                                  0.0}) +
            kPreviewTailSeconds;
    m_previewWallStartSeconds = wallStartSeconds;

    const int generation = ++m_previewGeneration;
    m_previewState = PreviewState::Loading;
    m_previewPendingLoads = 0;
    m_pPreviewButton->setText(tr("Stop"));
    m_pPreviewButton->setChecked(true);
    m_pView->setPreviewActive(true);

    const auto loadIntoPreviewDeck = [this, generation](
                                             BaseTrackPlayer* pPlayer,
                                             const TrackPointer& pTrack,
                                             const QString& group) {
        m_previewPendingLoads++;
        m_previewLoadConnections.append(connect(pPlayer,
                &BaseTrackPlayer::newTrackLoaded,
                this,
                [this, generation](TrackPointer) {
                    if (generation != m_previewGeneration ||
                            m_previewState != PreviewState::Loading) {
                        // A stale load must not start an old preview.
                        return;
                    }
                    if (--m_previewPendingLoads == 0) {
                        beginPreviewPlayback();
                    }
                }));
        // A failed load ejects the deck; abort instead of waiting forever.
        m_previewLoadConnections.append(connect(pPlayer,
                &BaseTrackPlayer::playerEmpty,
                this,
                [this, generation]() {
                    if (generation != m_previewGeneration) {
                        return;
                    }
                    stopPreview();
                }));
        m_pPlayerManager->slotLoadTrackToPlayer(pTrack,
                group,
#ifdef __STEM__
                mixxx::StemChannelSelection(),
#endif
                false);
    };

    // Reuse a preview deck that already holds the right track (e.g. on a
    // click-restart of the same pair) and skip the asynchronous reload.
    if (m_previewHasOutgoing &&
            pOutgoingPlayer->getLoadedTrack() != m_pOutgoingTrack) {
        loadIntoPreviewDeck(pOutgoingPlayer,
                m_pOutgoingTrack,
                PlayerManager::groupForPreviewDeck(0));
    }
    if (pIncomingPlayer->getLoadedTrack() != m_pIncomingTrack) {
        loadIntoPreviewDeck(pIncomingPlayer,
                m_pIncomingTrack,
                PlayerManager::groupForPreviewDeck(1));
    }
    if (m_previewPendingLoads == 0) {
        // Both decks already hold the right tracks: start right away.
        beginPreviewPlayback();
    }
}

void WTransitionEditor::beginPreviewPlayback() {
    disconnectPreviewLoadConnections();
    m_previewState = PreviewState::Playing;

    const PreviewDeckControls& out = m_previewDeckControls[0];
    const PreviewDeckControls& in = m_previewDeckControls[1];

    // Preview decks are headphone-only by construction, but pfl can have
    // been toggled off by the user.
    out.pPfl->set(1.0);
    in.pPfl->set(1.0);

    // The ramps drive pregain because headphone monitoring is pre-fade
    // listen; the channel faders are reset to unity (also self-healing
    // decks left silent by older code that ramped the fader).
    out.pVolume->set(1.0);
    in.pVolume->set(1.0);

    // Seek while stopped, then set the initial ramp gains and start.
    seekPreviewDeck(in,
            m_previewIncomingSeekSeconds,
            trackDurationSeconds(m_pIncomingTrack));
    if (m_previewHasOutgoing) {
        seekPreviewDeck(out,
                m_previewOutgoingStartSeconds,
                trackDurationSeconds(m_pOutgoingTrack));
        out.pPregain->set(previewOutgoingVolumeAt(0.0));
        out.pPlay->set(1.0);
    }
    if (m_previewIncomingStartElapsed <= 0.0) {
        // The incoming deck's entry moment is already due (intro-only
        // preview, or an overlap reaching back beyond the preview start).
        in.pPregain->set(previewIncomingVolumeAt(0.0));
        in.pPlay->set(1.0);
        m_previewIncomingStarted = true;
    } else {
        in.pPregain->set(0.0);
    }

    m_previewClock.start();
    m_pPreviewTimer->start();
    m_pView->setPlayheadWallSeconds(
            m_previewViewWallOffsetSeconds + m_previewWallStartSeconds);
}

void WTransitionEditor::slotPreviewTick() {
    if (m_previewState != PreviewState::Playing) {
        return;
    }
    const double elapsed = m_previewClock.elapsed() / 1000.0;
    m_pView->setPlayheadWallSeconds(m_previewViewWallOffsetSeconds +
            m_previewWallStartSeconds + elapsed);
    const PreviewDeckControls& out = m_previewDeckControls[0];
    const PreviewDeckControls& in = m_previewDeckControls[1];

    if (m_previewHasOutgoing) {
        out.pPregain->set(previewOutgoingVolumeAt(elapsed));
        if (!m_previewOutgoingStopped && elapsed >= m_previewOutroEndElapsed) {
            // The deck stops at the outro end.
            out.pPlay->set(0.0);
            m_previewOutgoingStopped = true;
        }
    }

    if (!m_previewIncomingStarted) {
        if (elapsed >= m_previewIncomingStartElapsed) {
            // For a negative v this moment is after the outgoing stop: the
            // gap in between stays truly silent, like the engine's delayed
            // start.
            in.pPregain->set(previewIncomingVolumeAt(elapsed));
            in.pPlay->set(1.0);
            m_previewIncomingStarted = true;
        }
    } else {
        in.pPregain->set(previewIncomingVolumeAt(elapsed));
    }

    if (elapsed >= m_previewEndElapsed) {
        stopPreview();
    }
}

void WTransitionEditor::stopPreview() {
    // Always invalidate pending track-load callbacks, even when no preview
    // is running, so a stale load can never start an old preview.
    m_previewGeneration++;
    disconnectPreviewLoadConnections();
    if (m_previewState == PreviewState::Inactive) {
        return;
    }
    m_previewState = PreviewState::Inactive;
    m_previewPendingLoads = 0;
    m_pPreviewTimer->stop();
    m_pView->setPlayheadWallSeconds(std::nullopt);
    m_pView->setPreviewActive(false);
    for (const PreviewDeckControls& deck : m_previewDeckControls) {
        if (deck.pPlay) {
            deck.pPlay->set(0.0);
        }
        // Restore both gains to unity: pregain because the ramps drive it,
        // volume to self-heal decks left at zero by older code.
        if (deck.pPregain) {
            deck.pPregain->set(1.0);
        }
        if (deck.pVolume) {
            deck.pVolume->set(1.0);
        }
    }
    m_pPreviewButton->setText(tr("Preview"));
    m_pPreviewButton->setChecked(false);
}

void WTransitionEditor::disconnectPreviewLoadConnections() {
    for (const QMetaObject::Connection& connection : m_previewLoadConnections) {
        disconnect(connection);
    }
    m_previewLoadConnections.clear();
}
