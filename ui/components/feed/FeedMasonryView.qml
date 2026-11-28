import QtQuick
import QtQuick.Controls
import Farcaster.Client

// Numeric layout lives in the native model. Repeater receives viewport
// rows and a small same-identity warm pool; all other rows remain numeric.
Flickable {
    id: view

    property var model: null
    property Component delegate
    property Component header
    property Component footer
    property var estimateHeight
    property real targetCardWidth: Theme.scaleUi(500)
    property int maximumColumns: 2
    property int layoutDirection: Theme.uiDirection
    property real gutter: Theme.space3
    property real outsideInset: gutter
    property real cacheBuffer: Qt.platform.os === "wasm" ? Math.min(height * 0.35, 280) : Math.min(height * 1.25, 1200)
    readonly property real retentionBuffer: cacheBuffer + Math.min(Qt.platform.os === "wasm" ? 240 : 1200,
        Math.max(Qt.platform.os === "wasm" ? 120 : 420, height * 1.15))

    // During movement, prioritize the actual viewport and a velocity-based
    // lookahead rather than starting every speculative Loader in the idle
    // cache. The retention boundary stays unchanged, so reverse scrolling
    // reuses existing cards instead of canceling their incubation.
    readonly property real motionAdmissionBuffer: moving
        ? Math.min(cacheBuffer, Math.max(height * 0.35, Math.abs(verticalVelocity) * 0.15))
        : cacheBuffer

    // Exact painted heights survive viewport eviction and reverse scrolling
    // in the native width/revision-specific sample cache.
    property var aspectMemory: ({})
    property var aspectOrder: []
    // A reservation belongs to a specific cast/media identity, not a texture.
    // Keep it across delegate destruction and reverse scrolling; a separate
    // cache below remembers intrinsic metadata for new presentations.
    property var mediaReservations: Object.create(null)
    property var mediaReservationOrder: []
    property var exposedMediaRows: Object.create(null)
    property var exposedMediaOrder: []
    function markMediaRowExposed(key) {
        const id = String(key || "")
        if (!id || exposedMediaRows[id]) return
        exposedMediaRows[id] = true
        exposedMediaOrder.push(id)
        if (exposedMediaOrder.length > 8192)
            delete exposedMediaRows[exposedMediaOrder.shift()]
    }
    function wasMediaRowExposed(key) {
        return Boolean(exposedMediaRows[String(key || "")])
    }
    function reserveMediaAspect(key, proposed) {
        const id = String(key || "")
        const value = Number(proposed)
        if (!id || !(value > 0) || !isFinite(value)) return 4 / 3
        if (Object.prototype.hasOwnProperty.call(mediaReservations, id))
            return mediaReservations[id]
        mediaReservationOrder.push(id)
        if (mediaReservationOrder.length > 8192)
            delete mediaReservations[mediaReservationOrder.shift()]
        mediaReservations[id] = value
        return value
    }
    function refineMediaAspect(key, ratio) {
        const id = String(key || "")
        const value = Number(ratio)
        if (!id || !(value > 0) || !isFinite(value)) return
        reserveMediaAspect(id, value)
        mediaReservations[id] = value
    }
    function aspectForKey(key) {
        return Number(aspectMemory[String(key)] || 0)
    }
    function rememberAspect(key, ratio) {
        const id = String(key || "")
        const value = Number(ratio || 0)
        if (!id || !(value > 0) || !isFinite(value)) return
        if (!Object.prototype.hasOwnProperty.call(aspectMemory, id)) {
            aspectOrder.push(id)
            if (aspectOrder.length > 600)
                delete aspectMemory[aspectOrder.shift()]
        }
        aspectMemory[id] = value
    }
    function retainHeight(key, revision, width, height) {
        if (!(height > 0) || !key) return
        if (layoutModel.retainHeight(key, revision, width, height, true, resizeInProgress))
            scheduleLayout()
    }

    readonly property int count: model ? model.count : 0
    readonly property Item headerItem: headerLoader.item
    readonly property Item footerItem: footerLoader.item
    readonly property real minimumCardWidth: Math.max(1, targetCardWidth * 0.76)
    readonly property real usableWidth: Math.max(1, width - outsideInset * 2)
    readonly property int columns: Math.max(1, Math.min(maximumColumns,
        Math.floor((usableWidth + gutter) / (minimumCardWidth + gutter))))
    readonly property real cardWidth: Math.max(1,
        (usableWidth - gutter * (columns - 1)) / columns)
    readonly property real leadingInset: outsideInset
    readonly property real rowsBottom: layoutModel.rowsBottom
    readonly property real shortestColumnBottom: layoutModel.shortestColumnBottom
    property bool arranging: false
    property bool positioned: false
    property bool relayoutPending: false
    property bool resizeInProgress: false
    property real committedCardWidth: 1
    // Bound Repeater/Loader construction, not geometry or media quality.
    readonly property int newSlotsPerPass: 3
    // A single retirement commonly costs several milliseconds. During a
    // flick, give input/scene synchronization a turn between destructions.
    // Idle work retains the cooperative deadline and larger drain budget.
    readonly property int retiredSlotsPerPass: moving ? 1 : 4
    // A single rich card may exceed this soft deadline; yield before the next.
    readonly property int retirementTimeBudgetMs: 5
    function viewportResized() {
        if (typeof renderingController !== "undefined" && renderingController
                && renderingController.shuttingDown === true)
            return
        if (!positioned || !visible) {
            scheduleLayout()
            return
        }
        resizeInProgress = true
        resizeSettleTimer.restart()
        scheduleLayout()
    }
    Timer {
        id: resizeSettleTimer
        interval: 160
        repeat: false
        onTriggered: {
            view.resizeInProgress = false
            view.forceLayout()
        }
    }

    signal layoutStarted()
    signal layoutFinished()

    clip: true
    // A single passive hover observer covers the masonry gutters, including
    // four-way intersections. Each admitted card receives its own local
    // coordinates; no offscreen item or extra hit target is instantiated.
    HoverHandler {
        id: masonryPointer
        enabled: view.visible && Theme.neonEnabled && !view.moving
        blocking: false
    }
    contentWidth: width
    contentHeight: Math.max(0, rowsBottom + footerLoader.height)
    flickableDirection: Flickable.VerticalFlick
    boundsBehavior: Flickable.DragOverBounds
    boundsMovement: Flickable.FollowBoundsBehavior
    activeFocusOnTab: true

    MasonryWindowModel {
        id: layoutModel
        objectName: "masonryWindowModel"
        sourceModel: view.model
        onGeometryInvalidated: view.scheduleLayout()
        onViewportInvalidated: view.scheduleAdmission()
    }

    function itemAtIndex(index) {
        const windowIndex = layoutModel.windowIndexForSource(index)
        return windowIndex >= 0 ? slots.itemAt(windowIndex) : null
    }
    function indexAt(x, y) { return layoutModel.indexAt(x, y) }

    function scheduleLayout() {
        if (typeof renderingController !== "undefined" && renderingController
                && renderingController.shuttingDown === true)
            return
        if (arranging) {
            relayoutPending = true
            return
        }
        if (!visible) return
        if (!layoutTimer.running) layoutTimer.start()
    }
    function scheduleAdmission() {
        if (typeof renderingController !== "undefined" && renderingController
                && renderingController.shuttingDown === true)
            return
        if (!admissionTimer.running) admissionTimer.start()
    }
    function updateAdmissions() {
        if (typeof renderingController !== "undefined" && renderingController
                && renderingController.shuttingDown === true)
            return
        // Only commit against completed numeric geometry. A hidden route
        // has no new admissions; ensure retirement still makes progress
        // when its visibility changes during an existing layout transaction.
        if (arranging || layoutTimer.running) {
            if (!view.visible) scheduleAdmission()
            return
        }
        const admissionStart = typeof renderingController !== "undefined" && renderingController
                && renderingController.stallDiagnosticsEnabled === true
                ? renderingController.diagnosticClockMs() : -1
        admissionTimer.stop()
        const publicationStart = layoutModel.admissionClockMs()
        const more = layoutModel.setViewport(contentY, height, motionAdmissionBuffer, retentionBuffer,
                                view.visible && positioned && height > 0,
                                view.resizeInProgress, view.newSlotsPerPass,
                                view.retiredSlotsPerPass, view.retirementTimeBudgetMs,
                                Qt.platform.os === "wasm" ? 2 : 4)
        // If publishing the slot shells already exhausted the budget, do
        // not start their rich subtrees before yielding to the frame clock.
        if (cardStartQueued && layoutModel.admissionClockMs() - publicationStart >= retirementTimeBudgetMs)
            cardStartTimer.start()
        if (more)
            scheduleAdmission()
        if (admissionStart >= 0)
            renderingController.recordUiOperation("magazine.admission", admissionStart, layoutModel.count)
    }
    function forceLayout() {
        commitLayout(null)
    }
    function commitLayout(positionViewport) {
        if (typeof renderingController !== "undefined" && renderingController
                && renderingController.shuttingDown === true)
            return
        if (arranging) {
            relayoutPending = true
            return
        }
        const traceStart = typeof renderingController !== "undefined" && renderingController
                && renderingController.stallDiagnosticsEnabled === true
                ? renderingController.diagnosticClockMs() : -1
        layoutTimer.stop()
        arranging = true
        layoutStarted()
        // A tall-media column can leave the centre of the viewport empty.
        // Probe further down for a real cast before relayout so source
        // geometry changes preserve the reader's stable-key scroll anchor.
        let anchorIndex = -1
        if (positioned && !moving && contentY > 0) {
            const probes = [Math.min(80, height / 4), height * 0.35, height * 0.7]
            for (let i = 0; i < probes.length && anchorIndex < 0; ++i)
                anchorIndex = indexAt(width / 2, contentY + probes[i])
        }
        const anchor = anchorIndex >= 0 ? layoutModel.geometryAt(anchorIndex) : null
        const offset = anchor && anchor.stableKey ? anchor.y - contentY : 0
        // Apply the card width in the same geometry transaction, then
        // restore the reading anchor before admitting/evicting anything.
        committedCardWidth = cardWidth
        const geometryStart = traceStart >= 0 ? renderingController.diagnosticClockMs() : -1
        layoutModel.relayout(columns, committedCardWidth, gutter, headerLoader.height + gutter,
                             leadingInset, layoutDirection === Qt.RightToLeft, true)
        if (geometryStart >= 0)
            renderingController.recordUiOperation("magazine.geometry", geometryStart, count)
        if (anchor && anchor.stableKey && !moving) {
            // A source-index is not identity when rows insert above the reader.
            const restored = layoutModel.geometryForKey(anchor.stableKey)
            if (restored && restored.stableKey)
                contentY = Math.max(0, Math.min(restored.y - offset,
                    Math.max(0, contentHeight - height)))
        }
        // An explicit navigation owns the viewport after geometry commits.
        // Reconcile the destination, not the outgoing viewport.
        if (positionViewport) positionViewport()
        positioned = true
        arranging = false
        updateAdmissions()
        layoutFinished()
        if (traceStart >= 0)
            renderingController.recordUiOperation("magazine.layout", traceStart, count)
        if (relayoutPending) {
            relayoutPending = false
            scheduleLayout()
        }
    }
    function positionViewAtBeginning() {
        cancelFlick()
        commitLayout(function() { contentY = 0 })
    }
    function positionViewAtIndex(index, mode) {
        cancelFlick()
        commitLayout(function() {
            const slot = layoutModel.geometryAt(index)
            if (!slot || !slot.stableKey) return
            const offset = mode === ListView.Center ? (height - slot.height) / 2 : 0
            contentY = Math.max(0, Math.min(slot.y - offset, Math.max(0, contentHeight - height)))
        })
    }
    function scrollBy(distance) {
        cancelFlick()
        contentY = Math.max(0, Math.min(contentY + distance, Math.max(0, contentHeight - height)))
    }
    Keys.onPressed: function(event) {
        switch (event.key) {
        case Qt.Key_PageDown: view.scrollBy(view.height * 0.85); break
        case Qt.Key_PageUp: view.scrollBy(-view.height * 0.85); break
        case Qt.Key_Home: view.positionViewAtBeginning(); break
        case Qt.Key_End: view.scrollBy(view.contentHeight); break
        case Qt.Key_Down: view.scrollBy(48); break
        case Qt.Key_Up: view.scrollBy(-48); break
        default: return
        }
        event.accepted = true
    }
    onModelChanged: scheduleLayout()
    onWidthChanged: viewportResized()
    onHeightChanged: {
        viewportResized()
        scheduleAdmission()
    }
    onContentYChanged: scheduleAdmission()
    // Refill the idle prefetch window after movement, even if contentY
    // has already reached its final position.
    onMovingChanged: {
        scheduleAdmission()
        if (!moving) schedulePlaceholderCleanup()
    }
    onVisibleChanged: {
        if (typeof renderingController !== "undefined" && renderingController
                && renderingController.shuttingDown === true)
            return
        if (!visible) {
            resizeSettleTimer.stop()
            admissionTimer.stop()
            cardStartTimer.stop()
            layoutTimer.stop()
            placeholderCleanupTimer.stop()
            resizeInProgress = false
            // Visibility already hides the outgoing page. Start its bounded
            // retirement on a later frame, outside the navigation input event.
            scheduleAdmission()
        } else {
            scheduleLayout()
            scheduleCardStart()
        }
    }
    onCacheBufferChanged: scheduleAdmission()
    onColumnsChanged: scheduleLayout()
    onCardWidthChanged: scheduleLayout()
    onLayoutDirectionChanged: scheduleLayout()
    onGutterChanged: scheduleLayout()
    onOutsideInsetChanged: scheduleLayout()
    Component.onCompleted: scheduleLayout()

    // Collect text/media measurements into one geometry commit per frame.
    Timer { id: layoutTimer; interval: 16; onTriggered: view.forceLayout() }
    // Yield between bounded admission transactions; explicit geometry
    // commits can still admit an initial batch without waiting for a timer.
    Timer { id: admissionTimer; interval: 16; onTriggered: view.updateAdmissions() }

    // Repeater publishes only inexpensive slot shells. Begin the two rich
    // Loader incubations after the native model transaction has returned.
    // Coalesce the first request without an extra frame of latency; a
    // costly publication or unfinished start batch yields to the frame clock.
    // Neither callback retains individual slots across event turns.
    property bool cardStartQueued: false
    function scheduleCardStart() {
        if (!visible || cardStartQueued || cardStartTimer.running
                || (typeof renderingController !== "undefined" && renderingController
                    && renderingController.shuttingDown === true))
            return
        cardStartQueued = true
        Qt.callLater(view.startCards)
    }
    Timer { id: cardStartTimer; interval: 16; onTriggered: view.startCards() }
    function startCards() {
        cardStartQueued = false
        if (!view.visible || cardStartTimer.running || (typeof renderingController !== "undefined"
                && renderingController && renderingController.shuttingDown === true))
            return
        const turnStart = layoutModel.admissionClockMs()
        const candidates = []
        for (let i = 0; i < slots.count; ++i) {
            const candidate = slots.itemAt(i)
            if (!candidate || candidate.retiring || candidate.admitted) continue
            const distance = Math.max(0, view.contentY - candidate.y - candidate.height,
                candidate.y - view.contentY - view.height)
            candidates.push({ slot: candidate, distance: distance })
        }
        candidates.sort((a, b) => a.distance - b.distance
            || a.slot.sourceIndex - b.slot.sourceIndex)
        const start = typeof renderingController !== "undefined" && renderingController
                && renderingController.stallDiagnosticsEnabled === true
            ? renderingController.diagnosticClockMs() : -1
        let started = 0
        for (let i = 0; i < candidates.length && started < view.newSlotsPerPass; ++i) {
            const slot = candidates[i].slot
            if (!slot || slot.retiring || slot.admitted) continue
            if (!view.visible) break
            slot.admitted = true
            ++started
            if (layoutModel.admissionClockMs() - turnStart >= view.retirementTimeBudgetMs)
                break
        }
        if (start >= 0 && started > 0)
            renderingController.recordUiOperation("magazine.startCard", start, started)
        if (candidates.length > started && view.visible) cardStartTimer.start()
    }

    // A skeleton is only needed until its card has been revealed. Retain
    // pending incubation across viewport crossings, but release completed
    // invisible skeleton trees while idle, one per event turn.
    function schedulePlaceholderCleanup() {
        if (!visible || moving || placeholderCleanupTimer.running
                || (typeof renderingController !== "undefined" && renderingController
                    && renderingController.shuttingDown === true))
            return
        placeholderCleanupTimer.start()
    }
    Timer {
        id: placeholderCleanupTimer
        interval: 16
        onTriggered: {
            if (!view.visible || view.moving) return
            if (typeof renderingController !== "undefined" && renderingController
                    && renderingController.shuttingDown === true) return
            for (let index = 0; index < slots.count; ++index) {
                const slot = slots.itemAt(index)
                if (slot && slot.releaseCompletedPlaceholder()) {
                    view.schedulePlaceholderCleanup()
                    break
                }
            }
        }
    }

    Loader {
        id: headerLoader
        width: view.width
        sourceComponent: view.header
        onHeightChanged: view.scheduleLayout()
    }

    Repeater {
        id: slots
        model: layoutModel
        onItemAdded: (index, item) => view.scheduleCardStart()
        delegate: Item {
            id: slot
            objectName: "masonrySlot"
            required property int sourceIndex
            required property string stableKey
            required property string revisionKey
            required property string presentationKind
            required property string mediaLayoutKind
            required property real cardX
            required property real cardY
            required property real cardHeight
            required property bool retiring
            required property bool parked
            onRetiringChanged: {
                if (!retiring) {
                    if (!admitted) view.scheduleCardStart()
                    widthMeasureTimer.restart()
                    if (cardReady) view.schedulePlaceholderCleanup()
                }
            }
            visible: !retiring
            enabled: !retiring
            property real measuredHeight: layoutModel.recalledHeight(stableKey, revisionKey, width)
            // A revision update (especially Like/Recast) can briefly shrink
            // the nested Qt Layout before it completes rearrangement.
            // Grow immediately, but only commit a smaller height after the
            // row has settled over another event-loop/frame boundary.
            property bool revisionSettling: false
            property bool placed: true
            // Latched for this identity. Leaving the viewport never cancels
            // an incubator that has already started.
            property bool admitted: false
            readonly property var loadedCard: cardLoader.item
            // A departed slot must not destroy a QQmlContext that still
            // owns an asynchronous card or skeleton. Finish the admitted
            // incubation invisibly, then release its bounded model slot.
            readonly property bool retirementProtected: cardLoader.status === Loader.Loading
                || visiblePlaceholder.status === Loader.Loading
                || (!!loadedCard && loadedCard.incubating === true)
            function publishRetirementProtection() {
                if (!stableKey || (typeof renderingController !== "undefined" && renderingController
                        && renderingController.shuttingDown === true))
                    return
                layoutModel.setRetirementProtected(stableKey, retirementProtected)
                if (!retirementProtected && retiring && !parked) view.scheduleAdmission()
            }
            onRetirementProtectedChanged: publishRetirementProtection()
            readonly property real paintedHeight: !loadedCard ? 0
                : loadedCard.resolvedHeight !== undefined
                  ? Number(loadedCard.resolvedHeight || 0)
                  : Math.max(Number(loadedCard.magazinePaintHeight || 0),
                      Number(loadedCard.implicitHeight || loadedCard.height || 0))
            readonly property bool contentReady: cardLoader.status === Loader.Ready
                && loadedCard !== null && loadedCard.incubating !== true
                && paintedHeight > 0
            // Do not reveal an actual card inside the previous estimated slot.
            // Once revealed, transient inner Layout notifications cannot
            // toggle its opacity or bring the skeleton back.
            property bool cardPresented: false
            readonly property bool presentationEligible: contentReady
                && Math.abs(Math.ceil(paintedHeight) - cardHeight) <= 1
            readonly property bool cardReady: cardLoader.status === Loader.Ready
                && loadedCard !== null && cardPresented
            onCardReadyChanged: if (cardReady) view.schedulePlaceholderCleanup()
            function releaseCompletedPlaceholder() {
                if (retiring || !cardReady || !visiblePlaceholder.requested
                        || visiblePlaceholder.status === Loader.Loading
                        || visiblePlaceholder.opacity > 0.01)
                    return false
                visiblePlaceholder.requested = false
                return true
            }
            // Never mutate a dependency from the binding's own NOTIFY
            // handler. Publish the presentation latch on the next event turn.
            onPresentationEligibleChanged: {
                if (presentationEligible && !cardPresented)
                    presentationCommit.start()
            }
            Timer {
                id: presentationCommit
                interval: 0
                repeat: false
                onTriggered: {
                    if (slot.presentationEligible)
                        slot.cardPresented = true
                }
            }
            readonly property bool intersectsViewport: !retiring && view.visible && view.positioned
                && y + height > view.contentY && y < view.contentY + view.height
            property bool everExposed: false
            function markExposed() {
                everExposed = true
                view.markMediaRowExposed(stableKey)
            }
            onIntersectsViewportChanged: if (intersectsViewport) markExposed()
            // Refining an unseen slot below the reader cannot push visible
            // cards away. A card already seen (including reverse scroll) is
            // not allowed to change its media reservation.
            function mayRefineMediaGeometry() {
                return !retiring && !everExposed && !view.wasMediaRowExposed(stableKey)
                    && !intersectsViewport && view.positioned && !view.moving
                    && y >= view.contentY + view.height + view.gutter
            }
            x: cardX
            y: cardY
            width: view.committedCardWidth
            height: Math.max(1, cardHeight)
            // The native slot boundary is authoritative. During a pending
            // Like or delayed rich preview, prevent a temporarily oversized
            // child from painting over the next independently placed card.
            // Once the actual painted extent is measured the native lane grows.
            clip: true

            function offerEstimate() {
                if (retiring || view.resizeInProgress || !view.estimateHeight || layoutModel.recalledHeight(stableKey, revisionKey, width) > 0)
                    return
                const hint = Number(view.estimateHeight(stableKey, presentationKind,
                                                        mediaLayoutKind, width))
                if (hint > 0 && isFinite(hint)
                        && layoutModel.retainHeight(stableKey, revisionKey, width, hint, false))
                    view.scheduleLayout()
            }
            function recordHeight() {
                const content = cardLoader.item
                if (retiring || !content || content.incubating === true)
                    return

                // A nested FeedRow Loader paints a provisional, potentially
                // much taller reservedHeight before SemanticFeedItem is ready.
                // Loader.height is NOT evidence of painted content: caching it
                // as an exact sample leaves a permanently empty 200-400px slot.
                // Prefer the inner item's resolvedHeight, not the outer Loader
                // reservation, even if the outer implicitHeight is nonzero.
                const hasResolvedHeight = content.resolvedHeight !== undefined
                const next = hasResolvedHeight
                    ? Number(content.resolvedHeight || 0)
                    : Math.max(Number(content.magazinePaintHeight || 0),
                        Number(content.implicitHeight || content.height || 0))
                if (next > 0 && isFinite(next)) {
                    const resolved = Math.ceil(next)
                    if (revisionSettling
                            && resolved < Math.max(cardHeight, measuredHeight) - 1)
                        return
                    if (Math.abs(resolved - measuredHeight) >= 1)
                        measuredHeight = resolved
                    view.retainHeight(stableKey, revisionKey, width, resolved)
                }
            }
            Component.onCompleted: {
                publishRetirementProtection()
                if (intersectsViewport) markExposed()
                if (presentationEligible) presentationCommit.start()
                // Avoid a synchronous QVariant/JS height estimate inside
                // rowsInserted. Measure or estimate on the next frame.
                widthMeasureTimer.restart()
            }
            onStableKeyChanged: {
                cardPresented = false
                if (presentationEligible) presentationCommit.restart()
                everExposed = view.wasMediaRowExposed(stableKey)
                if (intersectsViewport) markExposed()
                widthMeasureTimer.restart()
            }
            onRevisionKeyChanged: {
                revisionSettling = true
                revisionSettleTimer.restart()
                const previousPaintedHeight = measuredHeight
                measuredHeight = layoutModel.recalledHeight(stableKey, revisionKey, width)
                // A like/recast changes the row revision but not the cast's
                // text/media geometry. Retain its old painted height until
                // the updated content reports its own implicitHeight.
                if (!(previousPaintedHeight > 0)) widthMeasureTimer.restart()
            }
            onWidthChanged: {
                // Measure the actual rewrapped card after Qt Layout has
                // processed its new width; avoid a guessed height overwrite.
                widthMeasureTimer.restart()
            }
            Connections {
                target: view
                function onResizeInProgressChanged() {
                    if (!view.resizeInProgress)
                        widthMeasureTimer.restart()
                }
            }
            Timer {
                id: widthMeasureTimer
                interval: 16
                repeat: false
                onTriggered: {
                    if (slot.contentReady) slot.recordHeight()
                    else slot.offerEstimate()
                }
            }

            Timer {
                id: revisionSettleTimer
                interval: 48
                repeat: false
                onTriggered: {
                    slot.revisionSettling = false
                    slot.recordHeight()
                }
            }

            Loader {
                id: visiblePlaceholder
                objectName: "masonrySkeleton"
                anchors.fill: parent
                z: 2
                enabled: false
                // Admission is latched until the card has been revealed.
                // Viewport crossings never cancel an in-flight incubator.
                // Idle cleanup releases only a completed, hidden skeleton.
                property bool requested: false
                readonly property bool needed: slot.admitted && slot.placed && slot.intersectsViewport
                    && !slot.cardReady && !slot.retiring
                function requestIfNeeded() {
                    if (needed && !(typeof renderingController !== "undefined"
                            && renderingController && renderingController.shuttingDown === true))
                        requested = true
                }
                onNeededChanged: requestIfNeeded()
                onStatusChanged: if (slot.cardReady) view.schedulePlaceholderCleanup()
                onOpacityChanged: if (opacity <= 0.01 && slot.cardReady) view.schedulePlaceholderCleanup()
                Component.onCompleted: requestIfNeeded()
                active: requested
                // A hydrated card and its skeleton must never paint together.
                // Switch both in the same presentation transaction.
                visible: slot.intersectsViewport && !slot.cardReady
                    && status === Loader.Ready
                opacity: visible ? 1 : 0
                // A visible skeleton is a nontrivial item tree as well.
                // Incubate it rather than doing all of its construction in
                // the native model's rowsInserted call stack.
                asynchronous: true
                sourceComponent: Component {
                    Item {
                        Superellipse {
                            anchors.fill: parent
                            fillColor: Theme.surfaceRaised
                            borderWidth: 0
                            curveDepth: Theme.curveContainer
                        }
                        CastSkeleton {
                            width: parent.width
                            height: Math.min(parent.height, implicitHeight)
                            mediaPreview: slot.mediaLayoutKind !== "other"
                            animate: visiblePlaceholder.visible && !view.moving
                        }
                    }
                }
            }
            Loader {
                id: cardLoader
                objectName: "masonryCast"
                readonly property int rowIndex: slot.sourceIndex
                readonly property string stableKey: slot.stableKey
                readonly property string revisionKey: slot.revisionKey
                readonly property string presentationKind: slot.presentationKind
                readonly property string mediaLayoutKind: slot.mediaLayoutKind
                readonly property real slotY: slot.y
                readonly property bool sharedNeonPointerActive: !slot.retiring && masonryPointer.hovered && !view.moving
                readonly property real sharedNeonPointerX: masonryPointer.point.position.x - slot.x
                readonly property real sharedNeonPointerY: masonryPointer.point.position.y
                    + view.contentY - slot.y
                width: slot.width
                active: slot.admitted
                // Never render a partially incubated subtree. Once Ready,
                // preserve effective visibility for the real Cast's Layout
                // bindings (which depend on it), but keep paint/input gated
                // until its measured slot is committed. No crossfade.
                visible: status === Loader.Ready
                opacity: slot.cardReady ? 1 : 0
                enabled: slot.cardReady
                // Incubate costly CastItem trees over multiple frames.
                asynchronous: true
                sourceComponent: view.delegate
                onLoaded: slot.scheduleHeightMeasurement()
            }
            // Coalesce Layout's intermediate implicit-height notifications.
            // A new measurement is committed at most once per event turn;
            // the old measured slot stays in place during incubation.
            function scheduleHeightMeasurement() {
                if (!heightMeasurementTimer.running) heightMeasurementTimer.start()
            }
            Timer {
                id: heightMeasurementTimer
                interval: 0
                repeat: false
                onTriggered: slot.recordHeight()
            }
            Connections {
                target: cardLoader.item
                function onResolvedHeightChanged() { slot.scheduleHeightMeasurement() }
                function onIncubatingChanged() { slot.scheduleHeightMeasurement() }
                function onHeightChanged() { slot.scheduleHeightMeasurement() }
                function onImplicitHeightChanged() { slot.scheduleHeightMeasurement() }
                ignoreUnknownSignals: true
            }
        }
    }

    Loader {
        id: footerLoader
        y: view.rowsBottom
        width: view.width
        sourceComponent: view.footer
    }

    ScrollBar.vertical: GenyScrollBar {}
}
