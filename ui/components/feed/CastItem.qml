import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Farcaster.Client
import "StickerCatalog.js" as StickerCatalog

Item {
    id: root

    property var modelData
    // Snapshot only media-related inputs. Viewer counters and reaction
    // evidence remain live on modelData, but must not rebuild embed arrays.
    property var mediaContent: ({identity: "", text: "", parentUrl: "", artChannel: false, embeds: []})
    function synchronizeMediaContent() {
        const value = root.modelData || ({})
        const next = {
            identity: String(value.castId || value.hash || value.id || ""),
            text: String(value.text || ""),
            parentUrl: String(value.parentUrl || ""),
            artChannel: Boolean(value._artChannelSource),
            embeds: value.embeds || []
        }
        const previous = root.mediaContent
        if (previous && previous.identity === next.identity
                && previous.text === next.text && previous.parentUrl === next.parentUrl
                && previous.artChannel === next.artChannel
                && typeof mediaClassifier !== "undefined" && mediaClassifier !== null
                && typeof mediaClassifier.sameEmbedRecords === "function"
                && mediaClassifier.sameEmbedRecords(previous.embeds, next.embeds))
            return
        root.mediaContent = next
    }
    onModelDataChanged: root.synchronizeMediaContent()
    property bool compact: false
    property bool magazineCard: false
    property color mediaSurfaceColor: magazineCard ? Theme.surfaceRaised : Theme.backgroundPrimary
    property var sharedMediaGeometry: null
    property bool sharedNeonPointerActive: false
    property real sharedNeonPointerX: 0
    property real sharedNeonPointerY: 0
    property bool interactionsAvailable: false
    property bool enrichmentActive: true
    property double accountFid: 0
    property var scrollHost: null
    readonly property bool scrollMoving: root.scrollHost !== null
                                         && Boolean(root.scrollHost.moving)

    // Cast content owns its own bidi flow. The application shell may be RTL,
    // but a Latin cast must remain an LTR message and vice versa.
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    signal openRequested(string castId)
    signal profileRequested(double fid)
    signal replyRequested(var cast)
    signal quoteRequested(var cast)
    signal reactionRequested(string kind, var cast, bool active)
    signal removeRequested(var cast)
    signal externalRequested(string url)
    signal mediaRequested(var mediaItems, int index)
    signal authenticationRequested()

    function openConversation() {
        const castId = String(root.modelData.castId || "")
        if (!root.scrollMoving && castId.length > 0)
            root.openRequested(castId)
    }

    function resolveScrollHost() {
        let candidate = root.parent
        while (candidate !== null) {
            if (candidate.moving !== undefined && candidate.contentY !== undefined) {
                root.scrollHost = candidate
                return
            }
            candidate = candidate.parent
        }
        root.scrollHost = null
    }

    Component.onCompleted: {
        root.synchronizeMediaContent()
        root.resolveScrollHost()
        if (root.enrichmentActive && root.castChannel.length > 0
                && root.channelImageUrl.length === 0)
            channelDirectory.ensureChannelImage(root.castChannel)
        root.scheduleSupportingAdmission()
    }
    onParentChanged: {
        root.resolveScrollHost()
        root.scheduleSupportingAdmission()
    }
    // Keep the supporting subtree alive across payload revisions and motion.
    // URL/identity changes flow into its existing preview; async Loaders still
    // spread initial construction across frames.

    readonly property bool isOwnCast: Number(root.modelData.authorFid || 0) > 0
                                      && Number(root.modelData.authorFid || 0) === Number(root.accountFid)
    readonly property bool canDelete: root.isOwnCast && Boolean(root.modelData.castId)
    readonly property bool canDeleteNow: root.canDelete && root.interactionsAvailable
    readonly property bool hasWriteState: root.modelData.writeState !== undefined && root.modelData.writeState !== ""
    readonly property string parentCastId: String(root.modelData.parentCastId || "")
    readonly property bool hasParentCast: root.parentCastId.length > 0
    readonly property bool hasParentUrl: Boolean(root.modelData.parentUrl)
    readonly property string parentUrlText: String(root.modelData.parentUrl || "")
    readonly property string parentTokenLocator: TokenSemantic.canonicalLocator(root.parentUrlText)
    readonly property bool hasProtocolTokenParent: root.parentTokenLocator.length > 0
    readonly property bool hasHumanReadableParentUrl: root.hasParentUrl && !root.hasProtocolTokenParent
                                                       && !root.parentUrlText.startsWith("chain://")
                                                       && !root.parentUrlText.startsWith("farcaster://")
    // Farcaster uses CAIP-19 parent URLs for token tickers. That association is
    // metadata for the cast, not a reply/thread parent and must not render the
    // reply-context banner.
    // parent_url identifies channel/root context for many Farcaster casts; it
    // is not a reply target. Only a canonical parent cast should render the
    // reply-parent card.
    readonly property bool hasContext: root.hasParentCast || Boolean(root.modelData.isReply)
    readonly property var parentPreview: root.modelData.parentPreview || ({})
    readonly property bool hasParentPreview: Boolean(root.parentPreview.resolved)
                                               || (Boolean(root.parentPreview.castId)
                                                   && (Boolean(root.parentPreview.text)
                                                       || Boolean(root.parentPreview.author)
                                                       || Boolean(root.parentPreview.displayName)
                                                       || Boolean(root.parentPreview.avatarUrl)
                                                       || Number(root.parentPreview.createdAtMs || 0) > 0
                                                       || (root.parentPreview.embeds || []).length > 0))
    property bool parentHydrationTimedOut: false
    onParentCastIdChanged: root.parentHydrationTimedOut = false
    readonly property string castChannel: {
        const supplied = String(root.modelData.channelId || root.modelData.castChannel || "").trim()
        const source = String(root.modelData.parentUrl || "")
        const match = source.match(/\/(?:~\/)?channel\/([a-z0-9][a-z0-9_-]{0,63})(?:[/?#]|$)/i)
        const candidate = supplied || (match ? match[1] : "")
        return /^[a-z0-9][a-z0-9_-]{0,63}$/i.test(candidate) ? candidate : ""
    }
    readonly property string channelDisplayName: channelDirectory.imageRevision >= 0
        ? String(root.modelData.channelName
                 || channelDirectory.nameForChannel(root.castChannel) || root.castChannel) : ""
    readonly property string channelImageUrl: channelDirectory.imageRevision >= 0
        ? String(root.modelData.channelImageUrl
                 || channelDirectory.imageUrlForChannel(root.castChannel) || "") : ""
    // Bound the on-demand lookup to visible/hydrated casts; a long feed must
    // not launch a request for every off-screen channel.
    onEnrichmentActiveChanged: {
        if (root.enrichmentActive && root.castChannel.length > 0
                && root.channelImageUrl.length === 0)
            channelDirectory.ensureChannelImage(root.castChannel)
    }
    // Rich Cast v1 is detected from an ordinary protocol text + image pair.
    // This is an aesthetic hint, NOT verification of author or metric values;
    // all clients can still read the unchanged canonical Cast.
    readonly property bool genycasterStatsCast: {
        const text = String(root.modelData.text || "")
        return /^Genycaster Stats · [^\\n]{1,80}\\n/.test(text)
            && /\\nPowered by Genycaster\\s*$/.test(text)
            && root.visualEmbeds.length === 1
    }
    readonly property string authorName: root.modelData.displayName
        || root.authorHandle || qsTrId("genycaster.cast.unknown")
    // A provider's fid:<number> locator is not an @username.
    readonly property string authorHandle: {
        const value = String(root.modelData.username || root.modelData.author || "").trim().replace(/^@/, "")
        return /^fid:[0-9]+$/i.test(value) ? "" : value
    }
    readonly property string directionSeed: String(root.modelData.text || root.authorName || "")
    readonly property bool contentRtl: localizationController.isRightToLeftText(root.directionSeed)

    // Canonical embed grouping. Only image media belongs in the image gallery;
    // playable video, audio, file, collectible, cast-reference and link embeds
    // are each dispatched by EmbedPreview through the single media classifier.
    function embedFamily(embed) {
        const kind = String(embed && embed.kind ? embed.kind : "").toLowerCase()
        if (kind === "image" || kind === "video" || kind === "audio" || kind === "file")
            return kind
        if (typeof mediaClassifier !== "undefined" && mediaClassifier !== null) {
            const classified = mediaClassifier.classify(embed || {}, {})
            const family = String(classified.family || "web")
            if (family === "image" || family === "video" || family === "audio" || family === "file")
                return family
        }
        return kind === "cast-reference" || kind === "collectible" || kind === "nft"
               ? kind : "link"
    }

    function isVisualImage(embed) {
        if (root.embedFamily(embed) === "image")
            return true
        // Njal stickers are ordinary protocol image embeds. Some indexers
        // omit MIME metadata; recognize only pinned, reviewed URLs.
        if (StickerCatalog.isStickerUrl(root.normalizedEmbedUrl(embed)))
            return true
        if (!root.mediaContent.artChannel)
            return false
        const url = root.normalizedEmbedUrl(embed).toLowerCase()
        return url.indexOf("imagedelivery.net/") >= 0
                || url.indexOf("res.cloudinary.com/") >= 0
                || url.indexOf("i.imgur.com/") >= 0
                || url.indexOf("pbs.twimg.com/") >= 0
                || url.indexOf("arweave.net/") >= 0
                || url.indexOf("gateway.pinata.cloud/") >= 0
                || url.indexOf("nftstorage.link/") >= 0
                || url.indexOf("ipfs.io/") >= 0
                || url.indexOf("wrpcd.net/") >= 0
    }

    function normalizedEmbedUrl(embed) {
        return String(embed && (embed.url || embed.value) ? (embed.url || embed.value) : "").split("#")[0]
    }

    function previewMediaFromEmbeds(values) {
        const embeds = values || []
        for (let index = 0; index < embeds.length; ++index) {
            const value = embeds[index] || ({})
            const family = root.embedFamily(value)
            const source = String(value.imageSource || value.previewImage || value.artwork || "")
            if ((family === "image" || family === "video" || family === "collectible" || family === "nft")
                    && source.length > 0)
                return { source: source, family: family }
        }
        return ({ source: "", family: "" })
    }

    readonly property var parentMediaPreview: root.previewMediaFromEmbeds(root.parentPreview.embeds || [])

    function inferredTextToken() {
        if (typeof liveInsights === "undefined" || liveInsights === null)
            return null

        let locator = TokenSemantic.canonicalLocator(root.mediaContent.parentUrl)
        let targetUrl = ""
        const text = root.mediaContent.text

        // A direct token URL in cast text is stronger evidence than a cashtag.
        // Preserve that URL on the token card so the external-link action still
        // opens the author's original destination.
        if (locator.length === 0) {
            const urlMatches = text.match(/https?:\/\/[^\s<>]+/gi) || []
            for (let index = 0; index < urlMatches.length; ++index) {
                let candidate = String(urlMatches[index] || "")
                while (candidate.length > 0) {
                    const suffix = candidate[candidate.length - 1]
                    if (!/[.,!?;:]/.test(suffix) && suffix !== String.fromCharCode(41))
                        break
                    candidate = candidate.slice(0, -1)
                }
                const candidateLocator = TokenSemantic.locatorFromUrl(candidate)
                if (candidateLocator.length > 0) {
                    locator = candidateLocator
                    targetUrl = candidate
                    break
                }
            }
        }

        if (locator.length === 0)
            locator = TokenSemantic.canonicalLocator(
                        String(liveInsights.tokenLocatorForText(text) || ""))
        if (locator.length === 0)
            return null

        const source = root.mediaContent.embeds
        for (let index = 0; index < source.length; ++index) {
            if (TokenSemantic.sameLocator(TokenSemantic.locatorFromEmbed(source[index]), locator))
                return null
        }
        return {
            kind: "token-address",
            tokenLocator: locator,
            url: targetUrl,
            value: targetUrl,
            inferred: true
        }
    }

    function inferredTextLink() {
        const text = root.mediaContent.text
        const match = text.match(/https?:\/\/[^\s<>]+/i)
        if (!match || match.length === 0)
            return null
        let candidate = String(match[0])
        while (candidate.length > 0) {
            const suffix = candidate[candidate.length - 1]
            if (suffix !== "." && suffix !== "," && suffix !== "!" && suffix !== "?"
                    && suffix !== ";" && suffix !== ":" && suffix !== String.fromCharCode(41))
                break
            candidate = candidate.slice(0, -1)
        }
        if (candidate.length === 0)
            return null
        if (TokenSemantic.locatorFromUrl(candidate).length > 0)
            return null
        const canonical = candidate.split("#")[0]
        const source = root.mediaContent.embeds
        for (let index = 0; index < source.length; ++index) {
            if (root.normalizedEmbedUrl(source[index]) === canonical)
                return null
        }
        return { kind: "url", url: candidate, value: candidate, inferred: true }
    }

    readonly property var effectiveEmbeds: {
        const source = root.mediaContent.embeds
        const result = []
        for (let index = 0; index < source.length; ++index)
            result.push(source[index])
        const inferredToken = root.inferredTextToken()
        if (inferredToken !== null)
            result.push(inferredToken)
        const inferred = root.inferredTextLink()
        if (inferred !== null)
            result.push(inferred)
        return result
    }

    readonly property var embedPartition: {
        const values = root.effectiveEmbeds || []
        const visual = []
        const supporting = []
        // Classify each embed once. Both lists are consumed by the same cast
        // delegate, so two independent bindings only duplicate classifier work.
        for (let index = 0; index < values.length; ++index) {
            const value = values[index]
            if (root.isVisualImage(value))
                visual.push(value)
            else
                supporting.push(value)
        }
        return { visual: visual, supporting: supporting }
    }
    readonly property var visualEmbeds: root.embedPartition.visual
    readonly property var supportingEmbeds: root.embedPartition.supporting

    // Mixed-media supporting cards may instantiate a rich Web/Frame renderer.
    // Admit their subtree after the feed stops moving, without discarding an
    // already-admitted card when counters or preview metadata are refreshed.
    property bool supportingAdmitted: false
    property string admittedSupportingIdentity: ""

    function supportingIdentity() {
        return (root.supportingEmbeds || []).map(embed =>
            root.embedFamily(embed) + ":" + root.normalizedEmbedUrl(embed)).join("|")
    }

    function scheduleSupportingAdmission() {
        supportingAdmissionTimer.stop()
        const supporting = root.supportingEmbeds || []
        if (supporting.length === 0) {
            root.supportingAdmitted = false
            return
        }
        // Magazine already bounds admission at the outer card; its
        // supporting panel must be present before the first paint. Timeline
        // retains the separate mixed-image gate, except for link-only casts.
        if (!root.mediaFirst || root.magazineCard) {
            root.supportingAdmitted = true
            return
        }
        if (!root.supportingAdmitted && !root.scrollMoving && root.visible)
            supportingAdmissionTimer.start()
    }

    onSupportingEmbedsChanged: {
        const identity = root.supportingIdentity()
        if (root.admittedSupportingIdentity !== identity) {
            root.admittedSupportingIdentity = identity
            root.supportingAdmitted = false
        }
        root.scheduleSupportingAdmission()
    }
    onMediaFirstChanged: root.scheduleSupportingAdmission()
    onScrollMovingChanged: root.scheduleSupportingAdmission()
    onVisibleChanged: root.scheduleSupportingAdmission()

    Timer {
        id: supportingAdmissionTimer
        interval: 48
        repeat: false
        onTriggered: {
            if (!root.scrollMoving && root.visible && root.mediaFirst
                    && (root.supportingEmbeds || []).length > 0)
                root.supportingAdmitted = true
        }
    }

    // A simple single-web-link Cast can place its short author text inside
    // the destination card instead of rendering a detached paragraph above it.
    // Keep rich mentions, long text, galleries, mint pages and other media
    // on the existing interactive Cast renderer.
    readonly property bool combinedLinkCast: {
        if (root.magazineCard || root.mediaFirst || root.supportingEmbeds.length !== 1
                || root.displayText.length === 0 || root.displayText.length > 180
                || root.textPreviewTruncated)
            return false
        const embed = root.supportingEmbeds[0]
        if (root.embedFamily(embed) !== "link" || /[@#][a-z0-9_]/i.test(root.displayText))
            return false
        const url = root.normalizedEmbedUrl(embed).toLowerCase()
        return /^https?:\/\//.test(url)
               && !/(?:opensea\.io|superrare\.com|zora\.co|foundation\.app|manifold\.xyz|rarible\.com|magiceden\.io|highlight\.xyz|objkt\.com|mint\.fun)/.test(url)
               && !/\/mint(?:[/?#]|$)/.test(url)
    }
    readonly property bool mediaFirst: root.visualEmbeds.length > 0
    // Keep the artwork, caption, author row and engagement rail on one
    // symmetric mobile grid. The outer cast gutter remains untouched.
    // messageRow is the sole mobile horizontal inset. Descendants must not add
    // another side margin or the trailing edge becomes visually wider.
    readonly property real mediaContentInset: 0

    readonly property string displayText: {
        const source = String((root.modelData || {}).text || "")
        // URL embeds render as semantic preview cards. Keep the protocol text in
        // modelData for copy/share, but do not duplicate raw URLs in the cast body.
        return source.replace(/https?:\/\/[^\s<>]+/gi, " ")
                     .replace(/[ \t]+\n/g, "\n")
                     .replace(/\n[ \t]+/g, "\n")
                     .replace(/[ \t]{2,}/g, " ")
                     .replace(/\n{3,}/g, "\n\n")
                     .trim()
    }

    // Feed cards are previews, not a second detail surface. Bound by both
    // Unicode codepoints and logical lines so long prose, repeated linebreaks
    // and code blocks cannot create unbounded delegates. Keep the protocol
    // text unchanged for Conversation, copy and share.
    function makeTextPreview(value, characters, lines) {
        const original = String(value || "")
        const paragraphs = original.split(/\r\n|[\n\r\u2028\u2029]/)
        const lineLimited = paragraphs.slice(0, lines).join("\n")
        // QV4's Array.from(string) enumerates UTF-16 units on Qt 6.12.
        // Scan surrogate pairs explicitly and stop at the preview budget.
        let end = 0
        let count = 0
        while (end < lineLimited.length && count < characters) {
            const first = lineLimited.charCodeAt(end)
            const second = lineLimited.charCodeAt(end + 1)
            end += first >= 0xD800 && first <= 0xDBFF
                    && second >= 0xDC00 && second <= 0xDFFF ? 2 : 1
            ++count
        }
        const characterLimited = end < lineLimited.length
        if (!characterLimited && paragraphs.length <= lines)
            return {text: original, truncated: false}
        let preview = lineLimited.slice(0, end)
        // Never render a partial username, URL or trailing broken word as
        // an active link. Codepoint slicing also keeps surrogate pairs whole.
        if (characterLimited) {
            const boundary = Math.max(preview.lastIndexOf(" "), preview.lastIndexOf("\n"))
            if (boundary >= Math.floor(preview.length * 0.65))
                preview = preview.slice(0, boundary)
            else if (/@[A-Za-z0-9_.:-]*$/.test(preview))
                preview = preview.replace(/@[A-Za-z0-9_.:-]*$/, "")
        }
        // Qt's QV4 engine does not implement String.prototype.trimEnd().
        return {text: preview.replace(/\s+$/, "") + "…", truncated: true}
    }
    readonly property var textPreview: root.makeTextPreview(root.displayText,
        root.magazineCard ? 360 : root.compact ? 420 : 560, root.magazineCard ? 7 : 9)
    // Bind consumers to typed values, even during delegate initialization.
    readonly property bool textPreviewTruncated: Boolean(root.textPreview && root.textPreview.truncated)
    readonly property string textPreviewBody: root.textPreview ? String(root.textPreview.text || "") : ""

    // Cast permalinks are protocol identities, never the first media/embed URL.
    // Keep the copy action consistent with the footer Share menu and its
    // platform-aware public GenyCaster deep-link destination.
    readonly property string castPermalink: presentationBridge.castShareUrl(
        CastViews.normalizeHash(root.modelData.castId || ""))

    readonly property string firstExternalUrl: {
        const values = root.effectiveEmbeds || []
        for (let index = 0; index < values.length; ++index) {
            const candidate = String(values[index].url || values[index].value || "")
            if (/^https?:\/\//i.test(candidate)) return candidate
        }
        const match = root.mediaContent.text.match(/https?:\/\/[^\s<>]+/i)
        return match && match.length ? String(match[0]).replace(/[.,!?;:]+$/, "") : ""
    }

    readonly property var protocolEmbedUrls: {
        const values = root.effectiveEmbeds
        const result = []
        for (let index = 0; index < values.length; ++index) {
            const url = String(values[index].url || values[index].value || "")
            if (url.length > 0)
                result.push(url)
        }
        return result
    }

    function ltrText(value) {
        const isolate = String.fromCharCode(0x2066)
        const pop = String.fromCharCode(0x2069)
        return isolate + String(value || "") + pop
    }

    function ltrHandle(value) {
        return root.ltrText("@" + String(value || ""))
    }

    function parentLabel() {
        if (root.hasParentPreview) {
            const handle = String(root.parentPreview.author || "")
            const name = String(root.parentPreview.displayName || handle)
            const target = handle.length > 0 ? "@" + handle : name
            if (target.length > 0)
                return qsTrId("genycaster.cast.replying_to_value").arg(target)
            return qsTrId("genycaster.cast.replying_to_another_cast")
        }
        if (root.hasParentCast)
            return qsTrId("genycaster.cast.replying_to_another_cast")
        return qsTrId("genycaster.cast.reply_in_a_conversation")
    }

    function openMoreMenu() {
        castMenuLoader.active = true
        if (castMenuLoader.item)
            castMenuLoader.item.openAt(moreButton, root.contentRtl)
    }

    readonly property string menuCastId: String(root.modelData.castId || "")
    onMenuCastIdChanged: if (castMenuLoader) castMenuLoader.active = false

    readonly property string formattedTime: {
        const localeRevision = localizationController.revision
        return Number(root.modelData.createdAtMs || 0) > 0
            ? LocaleFormat.formatTimestamp(Number(root.modelData.createdAtMs))
            : String(root.modelData.time || "")
    }

    Timer {
        id: parentHydrationDeadline
        interval: 4500
        repeat: false
        running: root.hasParentCast && !root.hasParentPreview && !root.parentHydrationTimedOut
        onTriggered: root.parentHydrationTimedOut = true
    }

    // Keep the ordinary timeline compact without changing Magazine card sizing.
    implicitHeight: messageRow.implicitHeight + Theme.space2 - (root.magazineCard ? Theme.space2 : 0)
    // Qt Quick Layouts can temporarily report a shorter implicitHeight when
    // engagement counters or a late embed reflow. For Magazine, measure the
    // actual bottom of the final visible actions row instead. This property
    // does not feed back into the inner Layout's implicit size, preventing a
    // binding loop while its children are being rearranged.
    readonly property real magazinePaintHeight: root.magazineCard
        ? Math.max(root.implicitHeight,
            messageRow.y + messageSurface.y + messageContent.y
            + magazineActions.y + magazineActions.height
            + messageContent.anchors.bottomMargin + Theme.space1)
        : 0
    // The parent Loader measures implicitHeight, but the card must also have
    // actual paint geometry for anchored rich text/media and interaction hit
    // targets. Never leave a zero-height Item painting into the next slot.
    height: root.magazineCard ? Math.max(implicitHeight, magazinePaintHeight) : implicitHeight
    Accessible.description: (root.modelData.castId !== undefined ? qsTrId("genycaster.cast.view_conversation") : "")
                            + (Number(root.modelData.embedCount || 0) > 1
                               ? " · " + qsTrId("genycaster.cast.value_embeds").arg(LocaleFormat.formatInteger(Number(root.modelData.embedCount || 0))) : "")

    RowLayout {
        id: messageRow
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: root.magazineCard ? 0 : root.compact ? Theme.space2 : Theme.space3
        anchors.rightMargin: root.magazineCard ? 0 : root.compact ? Theme.space2 : Theme.space3
        anchors.topMargin: root.magazineCard ? 0 : Theme.space2
        anchors.bottomMargin: Theme.space1
        height: implicitHeight
        spacing: root.compact ? Theme.space1 : Theme.space3
        layoutDirection: Theme.uiDirection

        Item {
            visible: !root.compact
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: root.compact ? 0 : 42
            Layout.preferredHeight: root.compact ? 0 : 42
            Layout.topMargin: Theme.space1

            Avatar {
                anchors.fill: parent
                avatarSize: 42
                sourceUrl: root.modelData.avatarUrl || ""
                displayName: root.authorName
            }

            TapHandler {
                enabled: Number(root.modelData.authorFid || 0) > 0
                gesturePolicy: TapHandler.ReleaseWithinBounds
                onTapped: root.profileRequested(Number(root.modelData.authorFid))
            }
        }

        Item {
            id: messageSurface
            // Long URLs, nested quotes and external previews must stay inside
            // their own card when Magazine columns become narrow.
            clip: root.magazineCard
            HoverHandler {
                id: magazineCardPointer
                enabled: root.magazineCard && !root.scrollMoving && Theme.neonEnabled
                blocking: false
            }
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            // Reserve the exact content insets so rich media never gets clipped
            // when rows change height after asynchronous metadata arrives.
            implicitHeight: messageContent.implicitHeight + Theme.space2 * 2
                            + (root.magazineCard ? Theme.space2 * 2 : 0)

            // All feed families share one soft superellipse surface. Keeping
            // the wrapper outside media Loaders preserves delegate reuse.
            NeonSurface {
                id: magazineCardSurface
                anchors.fill: parent
                // A Timeline row is only a transparent Item. Creating a NeonSurface
                // on every visible Cast would allocate a needless scene-graph
                // surface and animate the GPU on ordinary feed scrolling.
                visible: root.magazineCard
                proximityPointerActive: root.magazineCard && root.sharedNeonPointerActive
                proximityPointerX: magazineCardSurface.mapFromItem(
                    root, root.sharedNeonPointerX, root.sharedNeonPointerY).x
                proximityPointerY: magazineCardSurface.mapFromItem(
                    root, root.sharedNeonPointerX, root.sharedNeonPointerY).y
                // Virtualized feed cards create the shader only on demand;
                // keep long lists cheap and avoid animation during flicking.
                interactive: root.magazineCard && !root.scrollMoving
                // Magazine Casts are genuine cards, not unbounded list rows.
                // Their quiet static perimeter follows the Kit's NeonCard.
                ambientNeon: root.magazineCard
                externalHovered: magazineCardPointer.hovered
                externalPointerX: magazineCardPointer.point.position.x
                externalPointerY: magazineCardPointer.point.position.y
                neonStrength: Theme.neonCardStrength
                fillColor: root.magazineCard ? Theme.surfaceRaised : "transparent"
                // Center a real hairline stroke inside the clipping slot so
                // its antialiasing and Neon shader share one coherent edge.
                borderWidth: root.magazineCard ? Theme.strokeHairline : 0
                borderColor: root.magazineCard
                    ? (magazineCardSurface.pointerActive ? Theme.borderDefault : Theme.borderMuted)
                    : "transparent"
                curveDepth: Theme.curveContainer
            }

            // Blank card padding opens the conversation, including media-only
            // casts. Do not route any point inside the content layout here:
            // its links, selection, media and engagement own their actions.
            TapHandler {
                id: conversationPaddingTap
                acceptedButtons: Qt.LeftButton
                gesturePolicy: TapHandler.DragThreshold
                property bool blocked: false
                onPressedChanged: if (pressed)
                    blocked = messageContent.contains(messageContent.mapFromItem(
                        messageSurface, point.position))
                onLongPressed: blocked = true
                onTapped: (eventPoint, button) => {
                    if (!blocked && !messageContent.contains(messageContent.mapFromItem(
                            messageSurface, eventPoint.position)))
                        root.openConversation()
                }
            }

            ColumnLayout {
                id: messageContent
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.leftMargin: root.magazineCard ? Theme.space4 : root.compact ? Theme.space2 : Theme.space4
                anchors.rightMargin: root.magazineCard ? Theme.space4 : root.compact ? Theme.space2 : Theme.space4
                anchors.topMargin: root.magazineCard ? Theme.space4 : Theme.space2
                anchors.bottomMargin: root.magazineCard ? Theme.space4 : Theme.space2
                // Media and its caption share a compact vertical cadence;
                // separate supporting cards retain normal breathing room.
                spacing: root.mediaFirst ? Theme.space1 : Theme.space2
                layoutDirection: Theme.uiDirection

                RowLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.leftMargin: root.mediaContentInset
                    Layout.rightMargin: root.mediaContentInset
                    spacing: Theme.space1
                    layoutDirection: Theme.uiDirection

                    Item {
                        visible: root.compact
                        Layout.preferredWidth: visible ? 36 : 0
                        Layout.preferredHeight: visible ? 36 : 0
                        Layout.alignment: Qt.AlignVCenter

                        Avatar {
                            anchors.fill: parent
                            avatarSize: 36
                            sourceUrl: root.modelData.avatarUrl || ""
                            displayName: root.authorName
                        }

                        TapHandler {
                            enabled: Number(root.modelData.authorFid || 0) > 0
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onTapped: root.profileRequested(Number(root.modelData.authorFid))
                        }
                    }

                    // Two-line identity, with channel attribution on the NAME
                    // line and time alongside the handle. Mobile must not
                    // reserve a third line for channel metadata.
                    ColumnLayout {
                        id: castAuthorIdentity
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 1

                        RowLayout {
                            id: castNameAndChannel
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: Theme.space1
                            layoutDirection: Theme.uiDirection

                            DirectionAwareLabel {
                                id: castAuthorName
                                Layout.minimumWidth: 0
                                // Never bind a child width to the arranging RowLayout width.
                                // This caused Qt 6 recursive rearrange warnings.
                                Layout.fillWidth: false
                                // A viewport-derived cap, not a preferredWidth
                                // binding fed back into the arranging RowLayout.
                                // Reserve room for time, emoji, channel and menu.
                                readonly property real nameWidthCap:
                                    root.compact
                                        ? Math.max(52, root.width * (root.castChannel.length > 0 ? 0.34 : 0.44))
                                        : root.magazineCard ? Math.max(76, root.width * 0.53)
                                        : root.castChannel.length > 0
                                            ? Math.max(78, root.width * 0.52)
                                            : Math.max(78, root.width * 0.76)
                                Layout.preferredWidth: Math.min(implicitWidth, nameWidthCap)
                                Layout.maximumWidth: nameWidthCap
                                text: root.authorName
                                color: Theme.ink
                                font.pixelSize: Theme.typeLabelSize
                                font.weight: Theme.weightDemiBold
                                elide: Text.ElideRight
                                wrapMode: Text.NoWrap

                                TapHandler {
                                    enabled: Number(root.modelData.authorFid || 0) > 0
                                    gesturePolicy: TapHandler.ReleaseWithinBounds
                                    onTapped: root.profileRequested(Number(root.modelData.authorFid))
                                }
                            }

                            RowLayout {
                                id: castInlineChannel
                                // At 300-360dp, an inline channel plus timestamp
                                // can push the author across the card gutter.
                                visible: root.castChannel.length > 0
                                         && (root.compact ? root.width >= 450
                                                          : (!root.magazineCard || root.width >= 390))
                                Layout.fillWidth: false
                                Layout.minimumWidth: 0
                                Layout.maximumWidth: Math.max(60, root.width * 0.32)
                                spacing: Theme.space1
                                layoutDirection: Theme.uiDirection

                                DirectionAwareLabel {
                                    text: qsTrId("genycaster.cast.in_channel")
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeCaptionSize
                                }
                                Avatar {
                                    Layout.preferredWidth: root.compact ? 18 : 20
                                    Layout.preferredHeight: Layout.preferredWidth
                                    avatarSize: Layout.preferredWidth
                                    sourceUrl: root.channelImageUrl
                                    forceAutomaticDownload: true
                                    displayName: root.castChannel
                                }
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    // Attribution uses the canonical channel slug, never its
                                    // mutable display title (e.g. /network-propaganda).
                                    forceLeftToRight: true
                                    text: "/" + root.castChannel
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeCaptionSize
                                    font.weight: Theme.weightDemiBold
                                    elide: Text.ElideRight
                                }
                            }

                            Item {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 1
                            }

                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: Theme.space2
                            layoutDirection: Theme.uiDirection

                            Label {
                                visible: root.authorHandle.length > 0
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                LayoutMirroring.enabled: false
                                text: root.authorHandle.length > 0 ? root.ltrHandle(root.authorHandle) : ""
                                font.family: Theme.latinFontFamily
                                color: Theme.inkMuted
                                font.pixelSize: Theme.typeMetaSize
                                horizontalAlignment: Theme.textStartAlignment
                                elide: Text.ElideRight
                                TapHandler {
                                    enabled: Number(root.modelData.authorFid || 0) > 0
                                    gesturePolicy: TapHandler.ReleaseWithinBounds
                                    onTapped: root.profileRequested(Number(root.modelData.authorFid))
                                }
                            }

                            SourceClientBadge {
                                objectName: "castSourceClientBadge"
                                clientName: String(root.modelData.sourceClient || "")
                                // A provider can legitimately omit source-client
                                // attribution. Do not force an empty Label to
                                // paint as a dark circular badge next to time.
                                visible: sanitizedName.length > 0
                                         && (!root.magazineCard || root.width >= 390)
                            }

                        }
                    }

                    // The time and overflow glyph now have ONE RowLayout,
                    // so they share the same vertical centre at every size.
                    // Do not offset the action by negative margins: the name
                    // and handle form a two-line column, not a single baseline.
                    RowLayout {
                        id: castTrailingMetadata
                        Layout.alignment: Qt.AlignTop
                        Layout.minimumWidth: 0
                        spacing: root.compact ? Theme.scaleUi(2) : Theme.space1
                        layoutDirection: Qt.LeftToRight

                        DirectionAwareLabel {
                            objectName: "compactCastAuthorMetadata"
                            visible: root.compact && !root.magazineCard
                                     && Number(root.modelData.createdAtMs || 0) > 0
                            Layout.alignment: Qt.AlignVCenter
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: Math.min(104, root.width * 0.25)
                            text: visible ? LocaleFormat.formatRelativeTime(
                                Number(root.modelData.createdAtMs)) : ""
                            color: Theme.inkSubtle
                            font.pixelSize: Theme.typeCaptionSize
                            elide: Text.ElideRight
                            forceLeftToRight: true
                        }

                        DirectionAwareLabel {
                            objectName: "magazineCastTime"
                            visible: root.magazineCard
                                     && Number(root.modelData.createdAtMs || 0) > 0
                            Layout.alignment: Qt.AlignVCenter
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: Math.min(104, root.width * 0.29)
                            text: visible ? LocaleFormat.formatRelativeTime(
                                Number(root.modelData.createdAtMs)) : ""
                            font.pixelSize: Theme.typeCaptionSize
                            color: Theme.inkSubtle
                            elide: Text.ElideRight
                            forceLeftToRight: true
                        }

                        ActionButton {
                            id: moreButton
                            Layout.alignment: Qt.AlignVCenter
                            compact: true
                            quiet: true
                            iconOnly: true
                            iconGlyph: Theme.iconMore
                            text: qsTrId("genycaster.cast.more_options")
                            onClicked: root.openMoreMenu()
                        }
                    }
                }

                RowLayout {
                    visible: root.hasWriteState
                    Layout.fillWidth: true
                    spacing: Theme.space2
                    layoutDirection: root.contentRtl ? Qt.RightToLeft : Qt.LeftToRight

                    Icon {
                        text: root.modelData.writeState === "confirmed" ? Theme.iconCheck
                              : root.modelData.writeState === "failed" ? Theme.iconWarning
                              : Theme.iconCloud
                        color: root.modelData.writeState === "confirmed" ? Theme.success
                               : root.modelData.writeState === "failed" ? Theme.warning : Theme.accent
                        preferredSize: Theme.typeCaptionSize
                    }

                    Label {
                        Layout.fillWidth: true
                        text: root.modelData.writeState === "confirmed"
                              ? (root.modelData.isReply ? qsTrId("genycaster.cast.reply_published") : qsTrId("genycaster.cast.published"))
                              : root.modelData.writeState === "failed"
                                ? (root.modelData.isReply ? qsTrId("genycaster.cast.reply_failed_saved_locally") : qsTrId("genycaster.cast.publish_failed_saved_locally"))
                                : root.modelData.writeState === "retry"
                                  ? qsTrId("genycaster.cast.queued_for_retry_saved_locally")
                                  : root.modelData.writeState === "blocked"
                                    ? qsTrId("genycaster.cast.waiting_for_write_authority_saved_locally")
                                    : (root.modelData.isReply ? qsTrId("genycaster.cast.replying_saved_locally") : qsTrId("genycaster.cast.publishing_saved_locally"))
                        color: root.modelData.writeState === "confirmed" ? Theme.success
                               : root.modelData.writeState === "failed" ? Theme.warning : Theme.accent
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.typeCaptionSize
                        font.weight: Theme.weightMedium
                        horizontalAlignment: root.contentRtl ? Text.AlignRight : Text.AlignLeft
                        elide: Text.ElideRight
                    }
                }

                Superellipse {
                    visible: root.hasContext
                    // Nested quote/reply excerpts must shrink within narrow
                    // Magazine cards without allowing long names or artwork to
                    // intrude into the next column.
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    clip: true
                    implicitHeight: contextLayout.implicitHeight + Theme.space2 * 2
                    // Muted inset with a narrow accent rail: reply context stays
                    // quieter than the cast body itself.
                    fillColor: Theme.surfaceMuted
                    borderWidth: 0
                    borderColor: "transparent"
                    curveDepth: Theme.curveCompact

                    RowLayout {
                        id: contextLayout
                        anchors.fill: parent
                        anchors.margins: Theme.space2
                        spacing: Theme.space2
                        layoutDirection: root.contentRtl ? Qt.RightToLeft : Qt.LeftToRight

                        Superellipse {
                            Layout.preferredWidth: 3
                            Layout.preferredHeight: Math.max(34, contextContent.implicitHeight)
                            fillColor: Theme.accent
                            curveDepth: 2
                        }

                        Avatar {
                            visible: root.hasParentPreview && Boolean(root.parentPreview.displayName || root.parentPreview.author || root.parentPreview.avatarUrl)
                            avatarSize: visible ? 28 : 0
                            sourceUrl: root.parentPreview.avatarUrl || ""
                            displayName: root.parentPreview.displayName || root.parentPreview.author || ""
                        }

                        ColumnLayout {
                            id: contextContent
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 1

                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                text: root.parentLabel()
                                color: Theme.accent
                                font.pixelSize: Theme.typeCaptionSize
                                font.weight: Theme.weightDemiBold
                                elide: Text.ElideRight
                            }

                            DirectionAwareLabel {
                                visible: root.hasParentPreview && String(root.parentPreview.text || "").replace(/https?:\/\/[^\s<>]+/gi, " ").trim().length > 0
                                Layout.fillWidth: true
                                text: String(root.parentPreview.text || "").replace(/https?:\/\/[^\s<>]+/gi, " ").trim()
                                color: Theme.inkMuted
                                font.pixelSize: Theme.typeCaptionSize
                                maximumLineCount: 2
                                wrapMode: Text.Wrap
                                elide: Text.ElideRight
                            }

                            RowLayout {
                                visible: !root.hasParentPreview
                                Layout.fillWidth: true
                                spacing: Theme.space1
                                layoutDirection: root.contentRtl ? Qt.RightToLeft : Qt.LeftToRight

                                GenySpinner {
                                    visible: root.hasParentCast && !root.parentHydrationTimedOut
                                    Layout.preferredWidth: visible ? 14 : 0
                                    Layout.preferredHeight: visible ? 14 : 0
                                    running: visible
                                    strokeWidth: 1.6
                                    color: Theme.inkMuted
                                }

                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: root.hasParentCast
                                          ? (root.parentHydrationTimedOut
                                             ? qsTrId("genycaster.cast.open_original_cast")
                                             : qsTrId("genycaster.cast.loading_original_cast"))
                                          : qsTrId("genycaster.cast.open_conversation_context")
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeMetaSize
                                    maximumLineCount: 2
                                    wrapMode: Text.Wrap
                                    elide: Text.ElideRight
                                }
                            }

                            RowLayout {
                                visible: root.hasParentPreview
                                         && (Number(root.parentPreview.replyCount || 0) > 0
                                             || Number(root.parentPreview.recastCount || 0) > 0
                                             || Number(root.parentPreview.likeCount || 0) > 0)
                                Layout.fillWidth: true
                                spacing: Theme.space3
                                layoutDirection: Qt.LeftToRight

                                RowLayout {
                                    visible: Number(root.parentPreview.replyCount || 0) > 0
                                    spacing: 3
                                    layoutDirection: Qt.LeftToRight
                                    Icon { text: Theme.iconReply; color: Theme.inkSubtle; preferredSize: 12 }
                                    Label {
                                        text: LocaleFormat.formatInteger(Number(root.parentPreview.replyCount || 0))
                                        color: Theme.inkSubtle
                                        font.pixelSize: Theme.typeCaptionSize
                                    }
                                }
                                RowLayout {
                                    visible: Number(root.parentPreview.recastCount || 0) > 0
                                    spacing: 3
                                    layoutDirection: Qt.LeftToRight
                                    Icon { text: Theme.iconRepost; color: Theme.inkSubtle; preferredSize: 12 }
                                    Label {
                                        text: LocaleFormat.formatInteger(Number(root.parentPreview.recastCount || 0))
                                        color: Theme.inkSubtle
                                        font.pixelSize: Theme.typeCaptionSize
                                    }
                                }
                                RowLayout {
                                    visible: Number(root.parentPreview.likeCount || 0) > 0
                                    spacing: 3
                                    layoutDirection: Qt.LeftToRight
                                    Icon { text: Theme.iconHeart; color: Theme.inkSubtle; preferredSize: 12 }
                                    Label {
                                        text: LocaleFormat.formatInteger(Number(root.parentPreview.likeCount || 0))
                                        color: Theme.inkSubtle
                                        font.pixelSize: Theme.typeCaptionSize
                                    }
                                }
                                Item { Layout.fillWidth: true }
                            }
                        }

                        Item {
                            visible: String(root.parentMediaPreview.source || "").length > 0
                            Layout.minimumWidth: 0
                            Layout.preferredWidth: visible ? (root.compact ? 64 : 78) : 0
                            Layout.preferredHeight: visible ? (root.compact ? 48 : 58) : 0
                            Layout.alignment: Qt.AlignVCenter

                            SuperellipseImage {
                                anchors.fill: parent
                                source: root.parentMediaPreview.source || ""
                                mediaCategory: "photos"
                                fillMode: Image.PreserveAspectCrop
                                fillColor: Theme.backgroundSecondary
                                borderWidth: 0
                                curveDepth: Theme.shapeMedia
                                showLoadingIndicator: false
                                showFailureIndicator: false
                            }

                            Superellipse {
                                visible: root.parentMediaPreview.family === "video"
                                anchors.centerIn: parent
                                width: 24
                                height: 24
                                fillColor: Qt.rgba(0, 0, 0, 0.58)
                                curveDepth: 12
                                Icon {
                                    anchors.centerIn: parent
                                    text: Theme.iconPlay
                                    color: "white"
                                    preferredSize: 12
                                }
                            }
                        }

                        Icon {
                            visible: root.hasParentCast
                            Layout.alignment: Qt.AlignVCenter
                            text: root.contentRtl ? Theme.iconArrowLeft : Theme.iconArrowRight
                            color: Theme.textTertiary
                            preferredSize: Theme.iconSizeSmall
                        }
                    }

                    TapHandler {
                        enabled: root.hasParentCast
                        gesturePolicy: TapHandler.ReleaseWithinBounds
                        onTapped: root.openRequested(String(root.parentCastId || root.parentPreview.castId || ""))
                    }
                }

                RowLayout {
                    layoutDirection: Theme.uiDirection
                    objectName: "genycasterStatsCastIdentity"
                    visible: root.genycasterStatsCast
                    Layout.fillWidth: true
                    Layout.preferredHeight: visible ? 26 : 0
                    spacing: Theme.space1
                    Icon {
                        text: Theme.iconSpark
                        color: Theme.accent
                        preferredSize: Theme.iconSizeSmall
                    }
                    Label {
                        text: qsTrId("genycaster.stats.card_title")
                        color: Theme.accent
                        font.pixelSize: Theme.typeCaptionSize
                        font.weight: Theme.weightDemiBold
                    }
                    Item { Layout.fillWidth: true }
                }

                // Always show the actual excerpt before the continuation link.
                // A short native Text layout does not depend on asynchronous
                // rich sidecars or Repeater delegate geometry.
                RichText {
                    objectName: "castTextExcerpt"
                    visible: root.textPreviewTruncated && !root.combinedLinkCast
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredHeight: visible ? implicitHeight : 0
                    sourceText: visible ? root.textPreviewBody : ""
                    bodyActivationEnabled: visible
                    onBodyActivated: root.openConversation()
                    onExternalRequested: url => root.externalRequested(url)
                }

                Loader {
                    id: castTextBody
                    objectName: "castTextBody"
                    active: root.displayText.length > 0 && !root.combinedLinkCast
                            && !root.textPreviewTruncated
                    visible: active
                    // Magazine cards are admitted only near the viewport; avoid
                    // abandoning unfinished rich/embedded QML incubation on
                    // rapid magazine scrolling or view changes.
                    // A short-lived rich text incubator is frequently
                    // invalidated when ListView recycles a cast mid-scroll.
                    // The outer row already throttles Timeline construction;
                    // create the small native text subtree synchronously.
                    asynchronous: false
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0

                    // Inline text owns its pointer events. A broad parent
                    // TapHandler also fires for @mentions/URL anchors and
                    // races the requested profile/link against opening the
                    // enclosing cast. Plain text still opens the conversation
                    // via RichInlineTextItem.plainTextActivated.
                    sourceComponent: Component {
                        RichCastRenderer {
                            castId: String(root.modelData.castId || "")
                            plainText: root.displayText
                            compact: root.compact
                            magazineCard: root.magazineCard
                            mediaSurfaceColor: root.mediaSurfaceColor
                            sharedMediaGeometry: root.sharedMediaGeometry
                            suppressedEmbedUrls: root.protocolEmbedUrls
                            onExternalRequested: url => root.externalRequested(url)
                            onMediaRequested: (mediaItems, index) => root.mediaRequested(mediaItems, index)
                            onBodyActivated: root.openConversation()
                            onCastRequested: castId => root.openRequested(castId)
                        }
                    }
                }

                Button {
                    id: readMoreLink
                    objectName: "castReadMore"
                    visible: root.textPreviewTruncated && !root.combinedLinkCast
                             && String(root.modelData.castId || "").length > 0
                    Layout.alignment: Theme.rtl ? Qt.AlignRight : Qt.AlignLeft
                    padding: 0
                    implicitWidth: Math.max(44, contentItem.implicitWidth)
                    implicitHeight: Math.max(root.compact ? 44 : 24, contentItem.implicitHeight)
                    text: qsTrId("genycaster.cast.read_more")
                    background: null
                    contentItem: DirectionAwareLabel {
                        text: readMoreLink.text
                        color: Theme.accent
                        font.pixelSize: Theme.typeLabelSize
                        font.weight: Theme.weightMedium
                        font.underline: readMoreLink.hovered || readMoreLink.visualFocus
                        verticalAlignment: Text.AlignVCenter
                    }
                    Accessible.role: Accessible.Link
                    Accessible.name: text
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    onClicked: root.openRequested(String(root.modelData.castId))
                }

                // Protocol cast order: author/parent, text, embedded media,
                // supporting cards and engagement. Never put images before the
                // author's text simply because the cast contains image embeds.
                Loader {
                    objectName: "castVisualMedia"
                    active: root.mediaFirst
                    visible: active
                    // Magazine cards are admitted only near the viewport; avoid
                    // abandoning unfinished rich/embedded QML incubation on
                    // rapid magazine scrolling or view changes.
                    asynchronous: !root.magazineCard
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.leftMargin: root.mediaContentInset
                    Layout.rightMargin: root.mediaContentInset
                    sourceComponent: Component {
                        CastEmbedsPanel {
                            magazineCard: root.magazineCard
                            mediaSurfaceColor: root.mediaSurfaceColor
                            sharedMediaGeometry: root.sharedMediaGeometry
                            visualEmbeds: root.visualEmbeds
                            supportingEmbeds: []
                            compact: root.compact
                            onExternalRequested: url => root.externalRequested(url)
                            onMediaRequested: (mediaItems, index) => root.mediaRequested(mediaItems, index)
                            onCastRequested: castId => root.openRequested(castId)
                        }
                    }
                }

                RowLayout {
                    visible: root.mediaFirst && !root.magazineCard
                    Layout.fillWidth: true
                    Layout.leftMargin: root.mediaContentInset
                    Layout.rightMargin: root.mediaContentInset
                    spacing: Theme.space2
                    layoutDirection: root.contentRtl ? Qt.RightToLeft : Qt.LeftToRight

                    EngagementBar {
                        Layout.fillWidth: true
                        compact: root.compact
                        scrollMoving: root.scrollMoving
                        enrichmentActive: root.enrichmentActive
                        showViews: false
                        replyCount: Number(root.modelData.replyCount || 0)
                        recastCount: Number(root.modelData.recastCount || 0)
                        likeCount: Number(root.modelData.likeCount || 0)
                        viewCount: root.modelData.viewCount === undefined ? null : root.modelData.viewCount
                        castId: String(root.modelData.castId || "")
                        castData: root.modelData
                        authorFid: Number(root.modelData.authorFid || 0)
                        castText: String(root.modelData.text || "")
                        contextText: String(root.modelData.text || "")
                        replyInteractive: root.interactionsAvailable
                                          && root.modelData.castId !== undefined
                                          && String(root.modelData.castId).length > 0
                        recastInteractive: replyInteractive
                        likeInteractive: replyInteractive
                        recastedByMe: Boolean(root.modelData.recastedByMe || false)
                        likedByMe: Boolean(root.modelData.likedByMe || false)
                        onReplyRequested: root.replyRequested(root.modelData)
                        onQuoteRequested: root.quoteRequested(root.modelData)
                        onRecastRequested: active => root.reactionRequested("recast", root.modelData, active)
                        onLikeRequested: active => root.reactionRequested("like", root.modelData, active)
                        onAuthenticationRequested: root.authenticationRequested()
                    }

                    DirectionAwareLabel {
                        visible: !root.compact && root.formattedTime.length > 0
                        text: root.formattedTime
                        color: Theme.inkSubtle
                        font.pixelSize: Theme.typeCaptionSize
                        font.weight: Theme.weightRegular
                        elide: Text.ElideRight
                    }
                }

                Loader {
                    // Magazine's outer card already incubates within a bounded
                    // viewport. Reserve its supporting panel from the first
                    // measured frame; waiting for scroll idle used to insert
                    // a whole link/NFT block below the painted photograph.
                    active: root.mediaFirst && root.supportingEmbeds.length > 0
                            && (root.magazineCard || root.supportingAdmitted)
                    visible: active
                    // Magazine cards are admitted only near the viewport; avoid
                    // abandoning unfinished rich/embedded QML incubation on
                    // rapid magazine scrolling or view changes.
                    asynchronous: !root.magazineCard
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.leftMargin: root.mediaContentInset
                    Layout.rightMargin: root.mediaContentInset
                    sourceComponent: Component {
                        CastEmbedsPanel {
                            magazineCard: root.magazineCard
                            mediaSurfaceColor: root.mediaSurfaceColor
                            sharedMediaGeometry: root.sharedMediaGeometry
                            visualEmbeds: []
                            supportingEmbeds: root.supportingEmbeds
                            castCaption: root.combinedLinkCast ? root.displayText : ""
                            compact: root.compact
                            onExternalRequested: url => root.externalRequested(url)
                            onMediaRequested: (mediaItems, index) => root.mediaRequested(mediaItems, index)
                            onCastRequested: castId => root.openRequested(castId)
                        }
                    }
                }

                Loader {
                    active: !root.mediaFirst && root.supportingEmbeds.length > 0
                    visible: active
                    // Magazine cards are admitted only near the viewport; avoid
                    // abandoning unfinished rich/embedded QML incubation on
                    // rapid magazine scrolling or view changes.
                    asynchronous: !root.magazineCard
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    sourceComponent: Component {
                        CastEmbedsPanel {
                            magazineCard: root.magazineCard
                            mediaSurfaceColor: root.mediaSurfaceColor
                            sharedMediaGeometry: root.sharedMediaGeometry
                            visualEmbeds: []
                            supportingEmbeds: root.supportingEmbeds
                            castCaption: root.combinedLinkCast ? root.displayText : ""
                            compact: root.compact
                            onExternalRequested: url => root.externalRequested(url)
                            onMediaRequested: (mediaItems, index) => root.mediaRequested(mediaItems, index)
                            onCastRequested: castId => root.openRequested(castId)
                        }
                    }
                }

                RowLayout {
                    id: magazineActions
                    visible: !root.mediaFirst || root.magazineCard
                    Layout.fillWidth: true
                    spacing: Theme.space2
                    layoutDirection: root.contentRtl ? Qt.RightToLeft : Qt.LeftToRight

                    EngagementBar {
                        Layout.fillWidth: true
                        compact: root.compact
                        scrollMoving: root.scrollMoving
                        enrichmentActive: root.enrichmentActive
                        showViews: false
                        replyCount: Number(root.modelData.replyCount || 0)
                        recastCount: Number(root.modelData.recastCount || 0)
                        likeCount: Number(root.modelData.likeCount || 0)
                        viewCount: root.modelData.viewCount === undefined ? null : root.modelData.viewCount
                        castId: String(root.modelData.castId || "")
                        castData: root.modelData
                        authorFid: Number(root.modelData.authorFid || 0)
                        castText: String(root.modelData.text || "")
                        contextText: String(root.modelData.text || "")
                        replyInteractive: root.interactionsAvailable
                                          && root.modelData.castId !== undefined
                                          && String(root.modelData.castId).length > 0
                        recastInteractive: replyInteractive
                        likeInteractive: replyInteractive
                        recastedByMe: Boolean(root.modelData.recastedByMe || false)
                        likedByMe: Boolean(root.modelData.likedByMe || false)
                        onReplyRequested: root.replyRequested(root.modelData)
                        onQuoteRequested: root.quoteRequested(root.modelData)
                        onRecastRequested: active => root.reactionRequested("recast", root.modelData, active)
                        onLikeRequested: active => root.reactionRequested("like", root.modelData, active)
                        onAuthenticationRequested: root.authenticationRequested()
                    }

                    DirectionAwareLabel {
                        visible: !root.compact && root.formattedTime.length > 0
                        text: root.formattedTime
                        color: Theme.inkSubtle
                        font.pixelSize: Theme.typeCaptionSize
                        font.weight: Theme.weightRegular
                        elide: Text.ElideRight
                    }
                }
            }

            // Right-click is for selecting/copying content. Only the explicit
            // three-dot button opens Cast actions.
        }
    }

    // Cards own their outlines; double timeline dividers only add clutter.

    // Keep contextual actions uninstantiated until requested by the user.
    Loader {
        id: castMenuLoader
        active: false
        sourceComponent: Component {
            CastActionsMenu {
                castData: root.modelData
                accountFid: root.accountFid
                interactionsAvailable: root.interactionsAvailable
                onOpenRequested: castId => root.openRequested(castId)
                onProfileRequested: fid => root.profileRequested(fid)
                onRemoveRequested: cast => root.removeRequested(cast)
            }
        }
    }

}
