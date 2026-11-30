import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Farcaster.Client

GenyAdaptiveDialog {
    id: root
    objectName: "settingsPopup"

    property int currentSection: 0
    property bool mobileIndexOpen: true
    property bool showRecoveryExplanation: false
    // Release categories are a bounded server-controlled enum. Use static
    // translation IDs so extraction/coverage checks can inspect every label.
    function releaseTypeLabel(kind) {
        switch (String(kind || "")) {
        case "fix": return qsTrId("genycaster.update.type_fix")
        case "improvement": return qsTrId("genycaster.update.type_improvement")
        case "feature": return qsTrId("genycaster.update.type_feature")
        case "security": return qsTrId("genycaster.update.type_security")
        case "maintenance": return qsTrId("genycaster.update.type_maintenance")
        default: return ""
        }
    }
    // Render localized channel independently from the numeric CMake version.
    function releaseChannelLabel(channel, number) {
        let label = ""
        switch (String(channel || "")) {
        case "alpha": label = qsTrId("genycaster.update.channel_alpha"); break
        case "beta": label = qsTrId("genycaster.update.channel_beta"); break
        case "rc": label = qsTrId("genycaster.update.channel_rc"); break
        case "stable": label = qsTrId("genycaster.update.channel_stable"); break
        default: return ""
        }
        return channel === "stable" ? label : label + " " + LocaleFormat.localizeDigits(number)
    }
    readonly property bool webAssembly: Qt.platform.os === "wasm"
    // Overlay.overlay measures the actual Qt window on both native desktop
    // and desktop WebAssembly. Popup parent widths may be transient during
    // incubation, incorrectly selecting the phone settings hierarchy.
    readonly property real viewportWidth: Overlay.overlay && Overlay.overlay.width > 0
                                          ? Overlay.overlay.width
                                          : (root.parent ? root.parent.width : 0)
    readonly property bool mobilePresentation: Qt.platform.os === "android"
                                              || (Qt.platform.os === "ios" && (typeof nativeIosTablet === "undefined" || !nativeIosTablet))
                                              || (viewportWidth > 0
                                                  && viewportWidth < Theme.breakpointMobile)
    function scrollToBeginning() {
        // Only explicit Settings entry resets state. Switching controls or
        // returning from a nested detail does not discard unsaved values.
        // Reset only the mounted page; inactive preferences are not instantiated.
        const pages = [mobileSettingsIndex, appearancePage.item, localePage.item,
                       marketPage.item, readSettingsPage.item, updatesPage.item,
                       recoveryPage.item, nodePage.item, notificationSettingsPage.item]
        for (let i = 0; i < pages.length; ++i) {
            const page = pages[i]
            if (page && page.contentItem)
                page.contentItem.contentY = 0
        }
    }

    function openMobileSection(section) {
        if (section === -1) {
            root.close()
            root.dataStorageRequested()
            return
        }
        if (section === -2) {
            root.close()
            root.signOutConfirmationRequested()
            return
        }
        if (section === -3 && root.webAssembly) {
            presentationBridge.openBrowserNativeDownloads()
            return
        }
        if (section < 0 || section > 7
                || (section === 5 && !presentationBridge.isAuthenticated)) return
        root.currentSection = section
        root.mobileIndexOpen = false
    }
    function sectionTitle(section) {
        const titles = [
            qsTrId("genycaster.settings.appearance"),
            qsTrId("genycaster.settings.language_region"),
            qsTrId("genycaster.settings.market_pulse"),
            qsTrId("genycaster.settings.content_loading"),
            qsTrId("genycaster.settings.updates"),
            qsTrId("genycaster.setup.recovery_title"),
            qsTrId("genycaster.nodes.title"),
            qsTrId("genycaster.settings.notifications")
        ]
        return titles[Math.max(0, Math.min(titles.length - 1, section))]
    }
    readonly property bool compactLayout: width < 640
    readonly property real navigationColumnWidth: Math.min(228, Math.max(186, width * 0.24))
    readonly property int contentColumns: !mobilePresentation && settingsPages.width >=
        Theme.scaleUi(740) * Math.max(1, Theme.fontScale) ? 2 : 1
    readonly property var proEntitlements: openProofConnections
        ? (openProofConnections.proEntitlements || ({})) : ({})
    readonly property bool marketProEligible:
        proEntitlements.status === "verified" && proEntitlements.eligible === true
    readonly property int marketAssetLimit: marketProEligible ? 16 : 4
    readonly property int enabledMarketCount: (liveInsights.marketCatalog || [])
        .filter(item=>Boolean(item.enabled)).length
    property bool marketInputError: false
    property bool validatorUrlError: false
    property bool customColorError: false
    // Reference to the color field while its page is mounted.
    property var accentEditor: null

    signal customAccentStudioRequested(string color)
    signal dataStorageRequested()
    signal signOutConfirmationRequested()
    signal profileRequested()
    signal recoverySignerRequested()
    signal proDetailsRequested()

    function applyCustomAccentColor(color) {
        Theme.beginPaletteSwitch()
        const applied = appearanceController.setCustomAccentColor(String(color || ""))
        root.customColorError = !applied
        if (applied && root.accentEditor)
            root.accentEditor.text = appearanceController.customAccentColor
        return applied
    }

    // Settings owns the entire application viewport on desktop and mobile.
    // Its opaque surface does not need a backdrop snapshot or dimming layer.
    // Both presentations reuse the same responsive settings content.
    blurSourceItem: null
    dimBackground: false
    // Keep the ordinary modal stacking level. Sign-out, recovery, Pro and
    // nested confirmation popups opened from Settings must appear above it.
    popupZ: 0
    mobileFullScreen: true
    desktopFullScreen: true
    showHandle: false
    contentPadding: mobilePresentation ? Theme.mobileGutter : Theme.space4
    width: parent ? parent.width : 1180
    height: parent ? parent.height : 780
    // Drawer/Popup inherits QtObject rather than Item. SafeArea belongs to
    // the overlay Item (or its Window.contentItem), never to the popup root.
    readonly property real navigationInset: root.mobilePresentation && parent
        ? Math.max(parent.SafeArea.margins.bottom,
                   // OS gesture navigation can be inset at Window level
                   // even when ApplicationWindow padded its content item.
                   parent.Window.window
                       ? parent.Window.window.SafeArea.margins.bottom : 0,
                   parent.Window.contentItem
                       ? parent.Window.contentItem.SafeArea.margins.bottom : 0) : 0
    mobileBottomPaddingExtra: Math.max(Theme.space3, root.navigationInset)

    onCurrentSectionChanged: if (root.currentSection === 7 && root.opened) openProofConnections.refreshPushPreferences()
    onDidOpen: {
        if (root.currentSection === 7) openProofConnections.refreshPushPreferences()
        if (!presentationBridge.isAuthenticated && root.currentSection === 5) {
            root.currentSection = 0
            root.mobileIndexOpen = true
        }
        if (root.accentEditor)
            root.accentEditor.text = appearanceController.customAccentColor
        root.customColorError = false
        root.showRecoveryExplanation = false
    }
    onDidClose: root.mobileIndexOpen = true
    Connections {
        target: presentationBridge
        function onAuthenticationStateChanged() {
            if (!presentationBridge.isAuthenticated && root.currentSection === 5) {
                root.currentSection = 0
                root.mobileIndexOpen = true
            }
        }
    }


    function formatStorageUsage(value) {
        const bytes = Math.max(0, Number(value || 0))
        if (bytes < 1024 * 1024)
            return LocaleFormat.formatNumber(bytes / 1024, 1) + " KiB"
        if (bytes < 1024 * 1024 * 1024)
            return LocaleFormat.formatNumber(bytes / (1024 * 1024), 1) + " MiB"
        return LocaleFormat.formatNumber(bytes / (1024 * 1024 * 1024), 2) + " GiB"
    }

    function indexFor(model, id) {
        for (let index = 0; index < model.length; ++index) {
            if (String(model[index].id) === String(id))
                return index
        }
        return 0
    }

    function marketSnapshotForKey(key) {
        const rows = liveInsights.marketAssets || []
        for (let index = 0; index < rows.length; ++index) {
            if (String(rows[index].key || "") === String(key || ""))
                return rows[index]
        }
        return ({})
    }

    function marketPrice(value) {
        return liveInsights.formatMarketPrice(Number(value || 0))
    }

    function marketChange(value) {
        const number = Number(value || 0)
        if (!Number.isFinite(number)) return "—"
        return (number >= 0 ? "+" : "") + LocaleFormat.formatNumber(number, 2) + "%"
    }

    function fallbackAssetIcon(asset) {
        const symbol = String(asset && asset.symbol ? asset.symbol : "").toLowerCase()
        const network = String(asset && asset.network ? asset.network : "").toLowerCase()
        if (symbol === "btc") return "crypto/bitcoin"
        if (symbol === "eth") return "crypto/ethereum"
        if (network === "base") return "crypto/base"
        return "crypto/ethereum"
    }

    component PreferenceGrid: GridLayout {
        columns: root.contentColumns
        uniformCellWidths: columns > 1
        columnSpacing: Theme.space3
        rowSpacing: root.mobilePresentation ? Theme.space4 : Theme.space3
        layoutDirection: Theme.uiDirection
    }

    component SettingsAction: ActionButton {
        Layout.fillWidth: root.mobilePresentation
        Layout.alignment: Theme.rtl ? Qt.AlignRight : Qt.AlignLeft
        Layout.maximumWidth: root.mobilePresentation ? Infinity : Theme.scaleUi(300)
        wrapText: !root.mobilePresentation
        alignStart: !root.mobilePresentation
    }

    component RecoveryPanel: Item {
        id: recoveryPanel
        default property alias controls: recoveryControls.data
        readonly property real inset: root.mobilePresentation ? 0 : Theme.space3
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.alignment: Qt.AlignTop
        implicitHeight: recoveryControls.implicitHeight + inset * 2

        children: [
            Superellipse {
                anchors.fill: parent
                visible: !root.mobilePresentation
                fillColor: Theme.surfaceMuted
                borderColor: Theme.borderSubtle
                borderWidth: Theme.strokeHairline
                curveDepth: Theme.curveContainer
            },
            ColumnLayout {
                id: recoveryControls
                anchors.fill: parent
                anchors.margins: recoveryPanel.inset
                spacing: root.mobilePresentation ? Theme.space4 : Theme.space3
            }
        ]
    }

    component ReadRangeCard: NeonSurface {
        id: rangeCard
        interactive: true
        ambientNeon: true
        neonStrength: Theme.neonPanelStrength

        property string titleText: ""
        property string descriptionText: ""
        property string iconGlyph: Theme.iconRefresh
        property int value: 20
        property int fromValue: 1
        property int toValue: 100
        signal valueRequested(int value)

        Layout.fillWidth: true
        implicitHeight: rangeContent.implicitHeight + Theme.space2 * 2
        fillColor: Theme.surfaceMuted
        borderWidth: Theme.strokeHairline
        borderColor: Theme.borderSubtle
        curveDepth: Theme.curveContainer

        ColumnLayout {
            id: rangeContent
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.space2
            spacing: Theme.space2

            RowLayout {
                Layout.fillWidth: true
                layoutDirection: Theme.uiDirection
                spacing: Theme.space2

                Superellipse {
                    Layout.preferredWidth: 36
                    Layout.preferredHeight: 36
                    fillColor: Theme.primarySurface
                    curveDepth: Theme.curveCompact
                    Icon { anchors.centerIn: parent; text: rangeCard.iconGlyph; color: Theme.accent; preferredSize: Theme.iconSizeSmall }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    DirectionAwareLabel {
                        Layout.fillWidth: true
                        text: rangeCard.titleText
                        color: Theme.ink
                        font.pixelSize: Theme.typeLabelSize
                        font.weight: Theme.weightDemiBold
                    }
                    DirectionAwareLabel {
                        Layout.fillWidth: true
                        text: rangeCard.descriptionText
                        color: Theme.inkMuted
                        font.pixelSize: Theme.typeCaptionSize
                        wrapMode: Text.Wrap
                    }
                }

                Superellipse {
                    Layout.preferredWidth: Math.max(48, rangeValueLabel.implicitWidth + Theme.space3)
                    Layout.preferredHeight: 28
                    fillColor: Theme.primarySurface
                    borderWidth: Theme.strokeHairline
                    borderColor: Theme.accent
                    curveDepth: 14
                    DirectionAwareLabel {
                        id: rangeValueLabel
                        anchors.centerIn: parent
                        text: LocaleFormat.formatInteger(rangeCard.value)
                        color: Theme.accent
                        font.pixelSize: Theme.typeCaptionSize
                        font.weight: Theme.weightBold
                        forceLeftToRight: true
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                layoutDirection: Qt.LeftToRight
                spacing: Theme.space2

                Label {
                    text: LocaleFormat.formatInteger(rangeCard.fromValue)
                    color: Theme.inkSubtle
                    font.pixelSize: Theme.typeCaptionSize
                }

                GenySlider {
                    id: rangeSlider
                    Layout.fillWidth: true
                    compact: true
                    from: rangeCard.fromValue
                    to: rangeCard.toValue
                    stepSize: 1
                    snapMode: Slider.SnapAlways
                    value: rangeCard.value
                    activeColor: Theme.accent
                    onMoved: rangeCard.valueRequested(Math.round(value))
                }

                Label {
                    text: LocaleFormat.formatInteger(rangeCard.toValue)
                    color: Theme.inkSubtle
                    font.pixelSize: Theme.typeCaptionSize
                }
            }
        }
    }

    component ReadToggleCard: NeonSurface {
        id: toggleCard
        interactive: true
        ambientNeon: true
        neonStrength: Theme.neonPanelStrength

        property string titleText: ""
        property string descriptionText: ""
        property string iconGlyph: Theme.iconSettings
        property bool checked: false
        signal checkedRequested(bool checked)

        Layout.fillWidth: true
        implicitHeight: toggleContent.implicitHeight + Theme.space2 * 2
        fillColor: Theme.surfaceMuted
        borderWidth: Theme.strokeHairline
        borderColor: Theme.borderSubtle
        curveDepth: Theme.curveContainer

        RowLayout {
            id: toggleContent
            anchors.fill: parent
            anchors.margins: Theme.space2
            layoutDirection: Theme.uiDirection
            spacing: Theme.space2

            Superellipse {
                Layout.preferredWidth: 36
                Layout.preferredHeight: 36
                fillColor: Theme.primarySurface
                curveDepth: Theme.curveCompact
                Icon { anchors.centerIn: parent; text: toggleCard.iconGlyph; color: Theme.accent; preferredSize: Theme.iconSizeSmall }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                DirectionAwareLabel {
                    Layout.fillWidth: true
                    text: toggleCard.titleText
                    color: Theme.ink
                    font.pixelSize: Theme.typeLabelSize
                    font.weight: Theme.weightDemiBold
                }
                DirectionAwareLabel {
                    Layout.fillWidth: true
                    text: toggleCard.descriptionText
                    color: Theme.inkMuted
                    font.pixelSize: Theme.typeCaptionSize
                    wrapMode: Text.Wrap
                }
            }

            GenySwitch {
                checked: toggleCard.checked
                onToggled: toggleCard.checkedRequested(checked)
            }
        }
    }

    // Neutral grouped settings rows: only the switch carries selection color.
    component NotificationSettingsHeading: DirectionAwareLabel {
        Layout.fillWidth: true
        color: Theme.ink
        font.pixelSize: Theme.typeLabelSize
        font.weight: Theme.weightDemiBold
        wrapMode: Text.Wrap
    }

    component NotificationSettingsGroup: Superellipse {
        id: parentGroup
        Layout.fillWidth: true
        fillColor: Theme.surfaceMuted
        borderColor: Theme.borderSubtle
        borderWidth: Theme.strokeHairline
        curveDepth: Theme.curveContainer
        implicitHeight: content.implicitHeight + Theme.space2 * 2
        default property alias rows: content.data
        property Item contentLayout: ColumnLayout {
            id: content
            parent: parentGroup
            anchors.fill: parent
            anchors.margins: Theme.space2
            spacing: 0
        }
    }
    component NotificationSettingsDivider: Rectangle {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.space2
        Layout.rightMargin: Theme.space2
        implicitHeight: Theme.strokeHairline
        color: Theme.divider
    }
    component NotificationSettingsSwitch: GenySwitch {
        Layout.fillWidth: true
        // Preserve a stable binding even if an asynchronous update fails.
        property bool selected: false
        signal changeRequested(bool value)
        checked: selected
        onToggled: {
            changeRequested(checked)
            checked = Qt.binding(() => selected)
        }
    }

    // Phone navigation mirrors the grouped Settings hierarchy used by
    // mobile clients. Detail screens reuse the actual desktop controls, so
    // there is one preferences model rather than decorative duplicate pages.
    component MobileSettingsGroup: ColumnLayout {
        id: group
        property string heading: ""
        property var entries: []
        spacing: Theme.space2
        Layout.fillWidth: true

        DirectionAwareLabel {
            visible: group.heading.length > 0
            Layout.fillWidth: true
            Layout.topMargin: Theme.space1
            Layout.leftMargin: Theme.space1
            Layout.rightMargin: Theme.space1
            text: group.heading
            color: Theme.inkSubtle
            font.pixelSize: Theme.typeLabelSize
            font.weight: Theme.weightDemiBold
        }

        NeonSurface {
            Layout.fillWidth: true
            implicitHeight: groupRows.implicitHeight
            curveDepth: Theme.space4
            fillColor: Theme.surfaceMuted
            borderWidth: Theme.strokeHairline
            borderColor: Theme.borderSubtle
            interactive: true
            ambientNeon: true
            neonStrength: Theme.neonPanelStrength
            clip: true

            ColumnLayout {
                id: groupRows
                width: parent.width
                spacing: 0

                Repeater {
                    model: group.entries
                    delegate: Item {
                        id: mobileSettingRow
                        required property int index
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.max(56, Theme.controlHeight + Theme.space2)
                        Accessible.role: Accessible.Button
                        Accessible.name: String(modelData.label || "")

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.space3
                            anchors.rightMargin: Theme.space3
                            spacing: Theme.space3
                            layoutDirection: Theme.uiDirection

                            Icon {
                                text: String(mobileSettingRow.modelData.icon || Theme.iconSettings)
                                preferredSize: Theme.iconSize
                                color: Theme.ink
                                Layout.preferredWidth: 26
                                Layout.alignment: Qt.AlignVCenter
                            }
                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: String(mobileSettingRow.modelData.label || "")
                                color: Theme.ink
                                font.pixelSize: Theme.typeBodySize
                                font.weight: Theme.weightMedium
                                elide: Text.ElideRight
                            }
                            Icon {
                                text: Theme.rtl ? Theme.iconArrowLeft : Theme.iconArrowRight
                                color: Theme.inkMuted
                                preferredSize: Theme.iconSizeSmall
                                Layout.alignment: Qt.AlignVCenter
                            }
                        }
                        Rectangle {
                            visible: mobileSettingRow.index + 1 < group.entries.length
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.leftMargin: Theme.space3
                            anchors.rightMargin: Theme.space3
                            height: Math.max(1, Theme.strokeHairline)
                            color: Theme.divider
                        }
                        TapHandler {
                            onTapped: root.openMobileSection(Number(mobileSettingRow.modelData.section))
                        }
                    }
                }
            }
        }
    }

        // Account identity is the entry point to Settings on both phone and desktop.
    // A single navigation treatment for desktop Settings. Active sections
    // use a quiet tinted surface and a slim direction-aware accent marker,
    // rather than unrelated full-blue ActionButton rectangles.
    component SettingsNavigationTab: Button {
        id: navTab
        property bool selected: false
        property string iconGlyph: Theme.iconSettings
        implicitHeight: 46
        hoverEnabled: true
        flat: true
        focusPolicy: Qt.StrongFocus
        Accessible.role: Accessible.PageTab
        Accessible.selected: selected

        contentItem: RowLayout {
            spacing: Theme.space2
            layoutDirection: Theme.uiDirection
            Icon {
                Layout.preferredWidth: Theme.scaleUi(22)
                preferredSize: Theme.iconSizeSmall
                text: navTab.iconGlyph
                color: navTab.selected ? Theme.accent : Theme.inkMuted
            }
            DirectionAwareLabel {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: navTab.text
                font.pixelSize: Theme.typeMetaSize
                font.weight: navTab.selected ? Theme.weightDemiBold : Theme.weightMedium
                color: navTab.selected ? Theme.accent
                      : navTab.hovered ? Theme.ink : Theme.inkMuted
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
            }
        }
        background: NeonStatePlate {
            selected: navTab.selected
            hovered: navTab.hovered
            pressed: navTab.down
            focused: Theme.keyboardFocusVisible(navTab)
            selectedFill: Theme.surfaceSelected
            hoverFill: Theme.surfaceHover
            pressedFill: Theme.surfacePressed
            cornerRadius: Theme.curveControl
            neonOnHover: true
            Superellipse {
                visible: navTab.selected
                width: 3
                curveDepth: width / 2
                exponent: 2
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.topMargin: Theme.space2
                anchors.bottomMargin: Theme.space2
                x: Theme.rtl ? parent.width - width : 0
                fillColor: Theme.accent
            }
        }
    }

    component SettingsProfileCard: NeonSurface {
            objectName: "settingsProfileCard"
            interactive: true
            ambientNeon: true
            neonStrength: Theme.neonCardStrength
            visible: presentationBridge.isAuthenticated
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 82 : 0
            fillColor: Theme.surfaceMuted
            borderWidth: Theme.strokeHairline
            borderColor: Theme.borderSubtle
            curveDepth: Theme.curveContainer
            RowLayout {
                anchors.fill: parent
                anchors.margins: Theme.space3
                layoutDirection: Theme.uiDirection
                spacing: Theme.space3
                Avatar {
                    sourceUrl: String(presentationBridge.accountAvatarUrl || "")
                    displayName: String(presentationBridge.accountName || "")
                    avatarSize: root.mobilePresentation ? 52 : 44
                    Layout.preferredWidth: root.mobilePresentation ? 52 : 44
                    Layout.preferredHeight: root.mobilePresentation ? 52 : 44
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space1
                    DirectionAwareLabel {
                        Layout.fillWidth: true
                        text: String(presentationBridge.accountName || presentationBridge.identityName || "")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.typeBodySize
                        font.weight: Theme.weightDemiBold
                        elide: Text.ElideRight
                    }
                    DirectionAwareLabel {
                        Layout.fillWidth: true
                        text: "@" + String(presentationBridge.accountUsername || "")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.typeMetaSize
                        elide: Text.ElideRight
                        visible: !presentationBridge.nativeCustodyAccount
                            && Boolean(presentationBridge.accountUsername)
                    }
                }
                Icon {
                    text: Theme.iconArrowRight
                    color: Theme.textSecondary
                    preferredSize: Theme.iconSize
                }
            }
            TapHandler { onTapped: root.profileRequested() }
            Accessible.role: Accessible.Button
            Accessible.name: qsTrId("genycaster.profile.edit_profile")
        }


    contentItem: ColumnLayout {
        spacing: root.mobilePresentation ? Theme.space2 : Theme.space3

        ModalHeader {
            visible: !root.mobilePresentation
            Layout.fillWidth: true
            title: qsTrId("genycaster.settings.title")
            subtitle: root.compactLayout ? "" : qsTrId("genycaster.settings.description")
            onCloseRequested: root.close()
        }

        // Full-height phone hierarchy: a persistent Back control and a
        // single vertically scrolling list. No compressed tabs or scroll trap.
        RowLayout {
            id: mobileSettingsHeader
            objectName: "mobileSettingsHeader"
            visible: root.mobilePresentation
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 58 : 0
            spacing: Theme.space2
            layoutDirection: Theme.uiDirection

            ActionButton {
                objectName: "mobileSettingsBack"
                Layout.preferredWidth: 48
                Layout.preferredHeight: 48
                compact: true
                quiet: true
                iconOnly: true
                iconGlyph: Theme.rtl ? Theme.iconArrowRight : Theme.iconArrowLeft
                text: root.mobileIndexOpen ? qsTrId("genycaster.shell.close")
                                           : qsTrId("genycaster.storage.back_to_settings")
                onClicked: {
                    if (root.mobileIndexOpen) root.close()
                    else root.mobileIndexOpen = true
                }
            }
            DirectionAwareLabel {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: root.mobileIndexOpen ? qsTrId("genycaster.settings.title")
                                           : root.sectionTitle(root.currentSection)
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                color: Theme.ink
                font.pixelSize: Theme.typeTitle3Size
                font.weight: Theme.weightBold
            }
            Item { Layout.preferredWidth: 48; Layout.preferredHeight: 48 }
        }

        ScrollView {
            id: mobileSettingsIndex
            objectName: "mobileSettingsIndex"
            visible: root.mobilePresentation && root.mobileIndexOpen
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
            ScrollBar.vertical: GenyScrollBar {}

            ColumnLayout {
                width: mobileSettingsIndex.availableWidth
                spacing: Theme.space4

                SettingsProfileCard {}

                MobileSettingsGroup {
                    objectName: "mobileNativeAppsSettingsEntry"
                    visible: root.webAssembly && presentationBridge.isAuthenticated
                    heading: qsTrId("genycaster.apps.native")
                    entries: [
                        { label: qsTrId("genycaster.apps.native"),
                          icon: Theme.iconDownload, section: -3 }
                    ]
                }

                MobileSettingsGroup {
                    visible: presentationBridge.isAuthenticated
                    heading: ""
                    entries: [
                        { label: qsTrId("genycaster.settings.mobile_recovery_options"), icon: "system/lock", section: 5 }
                    ]
                }
                MobileSettingsGroup {
                    visible: presentationBridge.isAuthenticated
                    heading: qsTrId("genycaster.settings.mobile_account_security")
                    entries: [
                        { label: qsTrId("genycaster.shell.sign_out"), icon: Theme.iconBack, section: -2 }
                    ]
                }
                MobileSettingsGroup {
                    heading: qsTrId("genycaster.settings.mobile_personalization")
                    entries: [
                        { label: qsTrId("genycaster.settings.appearance"), icon: Theme.iconPalette, section: 0 },
                        { label: qsTrId("genycaster.settings.language_region"), icon: Theme.iconLanguage, section: 1 },
                        { label: qsTrId("genycaster.settings.notifications"), icon: Theme.iconNotification, section: 7 }
                    ]
                }
                MobileSettingsGroup {
                    heading: qsTrId("genycaster.settings.mobile_feeds_content")
                    entries: [
                        { label: qsTrId("genycaster.settings.market_pulse"), icon: Theme.iconChart, section: 2 },
                        { label: qsTrId("genycaster.settings.content_loading"), icon: Theme.iconDownload, section: 3 },
                        { label: qsTrId("genycaster.nodes.title"), icon: Theme.iconCloud, section: 6 }
                    ]
                }
                MobileSettingsGroup {
                    heading: qsTrId("genycaster.settings.mobile_app_storage")
                    entries: [
                        { label: qsTrId("genycaster.storage.title"), icon: Theme.iconCloud, section: -1 },
                        { label: qsTrId("genycaster.settings.updates"), icon: Theme.iconRefresh, section: 4 }
                    ]
                }
                Item { Layout.preferredHeight: Theme.space5 }
            }
        }

        // Desktop: quiet, single-column navigation. No multi-row, cropped tabs.
        // Phones retain their dedicated full-height grouped settings index.
        RowLayout {
            objectName: "settingsWorkspace"
            visible: !root.mobilePresentation || !root.mobileIndexOpen
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: root.mobilePresentation ? Theme.space3 : Theme.space5
            layoutDirection: Theme.uiDirection

            Superellipse {
                visible: !root.mobilePresentation
                Layout.preferredWidth: root.navigationColumnWidth
                Layout.fillHeight: true
                fillColor: Theme.surfaceMuted
                curveDepth: Theme.curveContainer
                borderWidth: Theme.strokeHairline
                borderColor: Theme.borderSubtle
                ScrollView {
                    id: navigationScroll
                    anchors.fill: parent
                    anchors.margins: Theme.space2
                    clip: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                    ScrollBar.vertical: GenyScrollBar {}
                    ColumnLayout {
                        id: settingsNavigation
                        width: navigationScroll.availableWidth
                        spacing: Theme.space1
                    SettingsProfileCard {
                        visible: presentationBridge.isAuthenticated
                        Layout.fillWidth: true
                    }
                    ActionButton {
                        objectName: "desktopNativeAppsSettingsEntry"
                        visible: root.webAssembly && presentationBridge.isAuthenticated
                        Layout.fillWidth: true
                        compact: true
                        quiet: true
                        alignStart: true
                        iconGlyph: Theme.iconDownload
                        text: qsTrId("genycaster.apps.native")
                        onClicked: presentationBridge.openBrowserNativeDownloads()
                    }
                    DirectionAwareLabel {
                        Layout.fillWidth: true
                        text: qsTrId("genycaster.settings.mobile_personalization")
                        color: Theme.inkMuted
                        font.pixelSize: Theme.typeCaptionSize
                        Layout.topMargin: Theme.space2
                    }
                    Repeater {
                        model: [{ section: 0, label: qsTrId("genycaster.settings.appearance"), glyph: Theme.iconPalette },
                                { section: 1, label: qsTrId("genycaster.settings.language_region"), glyph: Theme.iconLanguage },
                                { section: 7, label: qsTrId("genycaster.settings.notifications"), glyph: Theme.iconNotification }]
                        delegate: SettingsNavigationTab {
                            id: navigationEntry1
                            required property var modelData
                            visible: Number(modelData.section) !== 5 || presentationBridge.isAuthenticated
                            objectName: Number(modelData.section) === 5 ? "settingsRecoveryTab" : "settingsNavigationItem"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            iconGlyph: String(modelData.glyph)
                            selected: root.currentSection === Number(modelData.section)
                            text: String(modelData.label)
                            onClicked: root.currentSection = Number(modelData.section)
                        }
                    }
                    DirectionAwareLabel {
                        Layout.fillWidth: true
                        text: qsTrId("genycaster.settings.mobile_feeds_content")
                        color: Theme.inkMuted
                        font.pixelSize: Theme.typeCaptionSize
                        Layout.topMargin: Theme.space2
                    }
                    Repeater {
                        model: [{ section: 2, label: qsTrId("genycaster.settings.market_pulse"), glyph: Theme.iconChart },
                                { section: 3, label: qsTrId("genycaster.settings.content_loading"), glyph: Theme.iconDownload },
                                { section: 6, label: qsTrId("genycaster.nodes.title"), glyph: Theme.iconCloud }]
                        delegate: SettingsNavigationTab {
                            id: navigationEntry2
                            required property var modelData
                            visible: Number(modelData.section) !== 5 || presentationBridge.isAuthenticated
                            objectName: Number(modelData.section) === 5 ? "settingsRecoveryTab" : "settingsNavigationItem"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            iconGlyph: String(modelData.glyph)
                            selected: root.currentSection === Number(modelData.section)
                            text: String(modelData.label)
                            onClicked: root.currentSection = Number(modelData.section)
                        }
                    }
                    DirectionAwareLabel {
                        Layout.fillWidth: true
                        text: qsTrId("genycaster.settings.mobile_app_storage")
                        color: Theme.inkMuted
                        font.pixelSize: Theme.typeCaptionSize
                        Layout.topMargin: Theme.space2
                    }
                    Repeater {
                        model: [{ section: 4, label: qsTrId("genycaster.settings.updates"), glyph: Theme.iconRefresh },
                                { section: 5, label: qsTrId("genycaster.setup.recovery_title"), glyph: "system/lock" }]
                        delegate: SettingsNavigationTab {
                            id: navigationEntry3
                            required property var modelData
                            visible: Number(modelData.section) !== 5 || presentationBridge.isAuthenticated
                            objectName: Number(modelData.section) === 5 ? "settingsRecoveryTab" : "settingsNavigationItem"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            iconGlyph: String(modelData.glyph)
                            selected: root.currentSection === Number(modelData.section)
                            text: String(modelData.label)
                            onClicked: root.currentSection = Number(modelData.section)
                        }
                    }

                    }
                }
            }

        StackLayout {
            id: settingsPages
            visible: !root.mobilePresentation || !root.mobileIndexOpen
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            currentIndex: root.currentSection
            onCurrentIndexChanged: {
                if (!Theme.reduceMotion && root.opened) sectionMotion.restart()
            }
            SequentialAnimation {
                id: sectionMotion
                NumberAnimation {
                    target: settingsPages
                    property: "opacity"
                    from: 0.32
                    to: 1.0
                    duration: Theme.motionEmphasis
                    easing.type: Easing.OutCubic
                }
            }

            Loader {
                id: appearancePage
                active: (!root.mobilePresentation || !root.mobileIndexOpen) && root.currentSection === 0
                asynchronous: false
                sourceComponent: Component {
            ScrollView {
                id: appearanceScroll
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                ScrollBar.vertical: GenyScrollBar {}

                PreferenceGrid {
                    width: appearanceScroll.availableWidth

                    ColumnLayout {
                        Layout.columnSpan: root.contentColumns
                        Layout.fillWidth: true
                        spacing: Theme.space1
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.appearance")
                            color: Theme.ink
                            font.pixelSize: Theme.typeTitle2Size
                            font.weight: Theme.weightBold
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.appearance_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeMetaSize
                            wrapMode: Text.Wrap
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        spacing: Theme.space2
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.mode")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                        }
                        // Match the text-selection column's explanatory row,
                        // so both segmented controls share one desktop baseline.
                        Item {
                            visible: root.contentColumns === 2
                            Layout.fillWidth: true
                            Layout.preferredHeight: visible && textSelectionDescription
                                ? textSelectionDescription.implicitHeight : 0
                        }
                        Superellipse {
                            Layout.fillWidth: true
                            Layout.maximumWidth: Theme.scaleUi(360)
                            Layout.alignment: Theme.rtl ? Qt.AlignRight : Qt.AlignLeft
                            implicitHeight: Theme.controlHeight + Theme.space1 * 2
                            fillColor: Theme.surfaceMuted
                            curveDepth: Theme.curveControl
                            RowLayout {
                                anchors.fill: parent
                                anchors.margins: Theme.space1
                                layoutDirection: Theme.uiDirection
                                spacing: Theme.space1
                                ActionButton {
                                    Layout.fillWidth: true
                                    quiet: true
                                    selected: appearanceController.themeMode === "system"
                                    iconGlyph: Theme.iconSystem
                                    text: qsTrId("genycaster.settings.mode_system")
                                    onClicked: { Theme.beginPaletteSwitch(); appearanceController.setThemeMode("system") }
                                }
                                ActionButton {
                                    Layout.fillWidth: true
                                    quiet: true
                                    selected: appearanceController.themeMode === "dark"
                                    iconGlyph: Theme.iconMoon
                                    text: qsTrId("genycaster.settings.mode_dark")
                                    onClicked: { Theme.beginPaletteSwitch(); appearanceController.setThemeMode("dark") }
                                }
                                ActionButton {
                                    Layout.fillWidth: true
                                    quiet: true
                                    selected: appearanceController.themeMode === "light"
                                    iconGlyph: Theme.iconSun
                                    text: qsTrId("genycaster.settings.mode_light")
                                    onClicked: { Theme.beginPaletteSwitch(); appearanceController.setThemeMode("light") }
                                }
                            }
                        }
                    }


                    // Action Button is a persistent device-local navigation shortcut.
                    // The icon follows its selected safe, built-in action.
                    ColumnLayout {
                        Layout.columnSpan: root.contentColumns
                        objectName: "mobileActionButtonPreferences"
                        // The floating navigation action is not a desktop setting.
                        // It appears on native phones and compact-width WASM only.
                        visible: root.mobilePresentation
                        Layout.fillWidth: true
                        spacing: Theme.space3

                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.mobile_action_title")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: qsTrId("genycaster.settings.mobile_action_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.mobile_action_function")
                            color: Theme.ink
                            font.pixelSize: Theme.typeMetaSize
                        }
                        GridLayout {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            columns: 2
                            uniformCellWidths: true
                            columnSpacing: Theme.space2
                            rowSpacing: Theme.space2

                            Repeater {
                                model: [
                                    {id:"compose",icon:Theme.iconPlus,label:qsTrId("genycaster.bottom_nav.create")},
                                    {id:"photo",icon:Theme.iconImage,label:qsTrId("genycaster.home.post_photo")},
                                    {id:"search",icon:Theme.iconSearch,label:qsTrId("genycaster.settings.mobile_action_search")},
                                    {id:"settings",icon:Theme.iconSettings,label:qsTrId("genycaster.settings.appearance")}
                                ]
                                delegate: ActionButton {
                                    required property var modelData
                                    objectName: "mobileActionChoice_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    compact: false
                                    quiet: true
                                    wrapText: true
                                    alignStart: true
                                    Layout.preferredHeight: 48
                                    iconGlyph: modelData.icon
                                    selected: Theme.mobileAction === modelData.id
                                    text: modelData.label
                                    onClicked: Theme.setMobileAction(modelData.id)
                                }
                            }
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.mobile_action_color")
                            color: Theme.ink
                            font.pixelSize: Theme.typeMetaSize
                        }
                        GridLayout {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            // Three labels and icons are too narrow on phones,
                            // especially with translated text. Preserve the
                            // compact desktop row while giving phones two columns.
                            columns: 2
                            uniformCellWidths: true
                            columnSpacing: Theme.space2
                            rowSpacing: Theme.space2
                            Repeater {
                                model: [
                                    {id:"blue",color:Theme.mobileActionBlue,label:qsTrId("genycaster.settings.mobile_action_blue")},
                                    {id:"coral",color:Theme.mobileActionCoral,label:qsTrId("genycaster.settings.mobile_action_coral")},
                                    {id:"theme",color:Theme.presetFill,label:qsTrId("genycaster.settings.mobile_action_theme")}
                                ]
                                delegate: Item {
                                    id: actionColorChoice
                                    required property var modelData
                                    objectName: "mobileActionColor_" + modelData.id
                                    readonly property bool isSelected: Theme.mobileActionColorPreset === modelData.id
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    Layout.preferredHeight: 44
                                    Accessible.role: Accessible.RadioButton
                                    Accessible.name: String(modelData.label)
                                    Accessible.checked: isSelected

                                    Superellipse {
                                        anchors.fill: parent
                                        curveDepth: Theme.curveControl
                                        fillColor: actionColorChoice.isSelected ? Theme.surfaceSelected
                                                  : colorHover.hovered ? Theme.surfaceHover : Theme.surfaceRaised
                                        borderWidth: 1
                                        borderColor: actionColorChoice.isSelected ? Theme.accent : Theme.borderSubtle
                                        Behavior on fillColor {
                                            ColorAnimation { duration: Theme.reduceMotion ? 0 : Theme.motionFast }
                                        }
                                    }
                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: Theme.space2
                                        anchors.rightMargin: Theme.space2
                                        spacing: Theme.space2
                                        layoutDirection: Theme.uiDirection
                                        Superellipse {
                                            Layout.preferredWidth: 19
                                            Layout.preferredHeight: 19
                                            curveDepth: width / 2
                                            exponent: 2
                                            fillColor: actionColorChoice.modelData.color
                                            borderWidth: 1
                                            borderColor: Theme.borderStrong
                                        }
                                        DirectionAwareLabel {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            text: actionColorChoice.modelData.label
                                            color: Theme.ink
                                            font.pixelSize: Theme.typeCaptionSize
                                            elide: Text.ElideRight
                                        }
                                        Icon {
                                            text: Theme.iconCheck
                                            preferredSize: 15
                                            color: Theme.accent
                                            opacity: actionColorChoice.isSelected ? 1 : 0
                                        }
                                    }
                                    HoverHandler { id: colorHover; cursorShape: Qt.PointingHandCursor }
                                    TapHandler {
                                        gesturePolicy: TapHandler.ReleaseWithinBounds
                                        onTapped: Theme.setMobileActionColor(actionColorChoice.modelData.id)
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        visible: root.contentColumns === 1
                        Layout.fillWidth: true
                        height: Theme.strokeHairline
                        color: Theme.divider
                    }

                    ColumnLayout {
                        objectName: "textSelectionPreference"
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        spacing: Theme.space2
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.text_selection")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                        }
                        DirectionAwareLabel {
                            id: textSelectionDescription
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.text_selection_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.Wrap
                        }
                        // A bounded segmented selector rather than two buttons
                        // spanning the entire inspector. The parent still
                        // shrinks on phones and mirrors correctly in RTL.
                        Superellipse {
                            objectName: "textSelectionSegment"
                            Layout.fillWidth: true
                            Layout.maximumWidth: Theme.scaleUi(360)
                            Layout.alignment: Theme.rtl ? Qt.AlignRight : Qt.AlignLeft
                            implicitHeight: Theme.compactControlHeight + Theme.space1 * 2
                            fillColor: Theme.surfaceMuted
                            borderWidth: Theme.strokeHairline
                            borderColor: Theme.borderSubtle
                            curveDepth: Theme.curveControl

                            RowLayout {
                                anchors.fill: parent
                                anchors.margins: Theme.space1
                                layoutDirection: Theme.uiDirection
                                spacing: Theme.space1

                                ActionButton {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    compact: true
                                    quiet: true
                                    selected: textSelectionSettings.mode === "genycaster"
                                    Accessible.role: Accessible.RadioButton
                                    Accessible.checked: selected
                                    text: qsTrId("genycaster.settings.selection_genycaster")
                                    onClicked: textSelectionSettings.setMode("genycaster")
                                }
                                ActionButton {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    compact: true
                                    quiet: true
                                    selected: textSelectionSettings.systemSelectionEnabled
                                    enabled: textSelectionSettings.nativeAvailable
                                    Accessible.role: Accessible.RadioButton
                                    Accessible.checked: selected
                                    text: qsTrId("genycaster.settings.selection_system")
                                    onClicked: textSelectionSettings.setMode("system")
                                }
                            }
                        }
                        DirectionAwareLabel {
                            visible: !textSelectionSettings.nativeAvailable
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            font.pixelSize: Theme.typeCaptionSize
                            color: Theme.inkMuted
                            text: qsTrId("genycaster.settings.selection_browser_limit")
                        }
                    }

                    Rectangle { Layout.columnSpan: root.contentColumns; Layout.fillWidth: true; height: 1; color: Theme.divider }

                    ColumnLayout {
                        Layout.columnSpan: root.contentColumns
                        Layout.fillWidth: true
                        spacing: Theme.space2
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.color_theme")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                        }

                        // The eight built-in presets and the custom editor
                        // share one adaptive grid. On desktop the editor sits
                        // beside the two-row palette instead of occupying a
                        // large, duplicated full-width stack.
                        GridLayout {
                            id: colorThemeLayout
                            objectName: "colorThemeLayout"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            layoutDirection: Theme.uiDirection
                            columns: appearanceScroll.availableWidth >= Theme.scaleUi(850) ? 2 : 1
                            columnSpacing: Theme.space3
                            rowSpacing: Theme.space2

                            GridLayout {
                                id: palettePresets
                                objectName: "palettePresets"
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.preferredWidth: colorThemeLayout.columns === 2
                                    ? appearanceScroll.availableWidth * 0.57
                                    : appearanceScroll.availableWidth
                                Layout.alignment: Qt.AlignTop
                                layoutDirection: Theme.uiDirection
                                columns: appearanceScroll.availableWidth >= 520 ? 4
                                         : appearanceScroll.availableWidth >= 350 ? 3 : 2
                                uniformCellWidths: true
                                rowSpacing: Theme.space1
                                columnSpacing: Theme.space1

                                Repeater {
                                    // IDs are immutable: do not recreate eight
                                    // delegates on every Light/Dark change.
                                    model: ["platform", "geny", "ocean", "violet",
                                            "ember", "rose", "mint", "mono"]
                                    delegate: Item {
                                        id: themePreset
                                        required property string modelData
                                        readonly property string presetId: modelData
                                        readonly property string presetLabel:
                                            presetId === "platform" ? Theme.platformName
                                            : presetId === "geny" ? qsTrId("genycaster.settings.theme_geny")
                                            : presetId === "ocean" ? qsTrId("genycaster.settings.theme_ocean")
                                            : presetId === "violet" ? qsTrId("genycaster.settings.theme_violet")
                                            : presetId === "ember" ? qsTrId("genycaster.settings.theme_ember")
                                            : presetId === "rose" ? qsTrId("genycaster.settings.theme_rose")
                                            : presetId === "mint" ? qsTrId("genycaster.settings.theme_mint")
                                            : qsTrId("genycaster.settings.theme_mono")
                                        readonly property color presetSwatch:
                                            presetId === "platform" ? Theme.swatchPlatform
                                            : presetId === "geny" ? Theme.swatchGeny
                                            : presetId === "ocean" ? Theme.swatchOcean
                                            : presetId === "violet" ? Theme.swatchViolet
                                            : presetId === "ember" ? Theme.swatchEmber
                                            : presetId === "rose" ? Theme.swatchRose
                                            : presetId === "mint" ? Theme.swatchMint
                                            : Theme.swatchMono
                                        readonly property bool selected: appearanceController.colorThemeId === presetId

                                        function selectPreset() {
                                            if (selected) return
                                            Theme.beginPaletteSwitch()
                                            appearanceController.setColorThemeId(presetId)
                                        }

                                        activeFocusOnTab: true
                                        Keys.onPressed: event => {
                                            if (event.key === Qt.Key_Space || event.key === Qt.Key_Return
                                                    || event.key === Qt.Key_Enter) {
                                                themePreset.selectPreset()
                                                event.accepted = true
                                            }
                                        }
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        Layout.preferredHeight: Theme.scaleUi(70)
                                        Accessible.role: Accessible.RadioButton
                                        Accessible.name: themePreset.presetLabel
                                        Accessible.checked: selected
                                        Accessible.onPressAction: themePreset.selectPreset()

                                        // No selected rectangular plate: the
                                        // circular swatch and its ring alone
                                        // convey selection, hover, and focus.
                                        ColumnLayout {
                                            anchors.fill: parent
                                            spacing: Theme.space1

                                            Item {
                                                Layout.alignment: Qt.AlignHCenter
                                                Layout.preferredWidth: 42
                                                Layout.preferredHeight: 42

                                                Superellipse {
                                                    anchors.fill: parent
                                                    curveDepth: width / 2
                                                    exponent: 2
                                                    fillColor: "transparent"
                                                    borderWidth: themePreset.selected
                                                                 || themePreset.activeFocus ? 2
                                                                 : presetHover.hovered ? 1 : 0
                                                    borderColor: themePreset.activeFocus
                                                                 ? Theme.focus
                                                                 : themePreset.selected ? Theme.accent
                                                                 : Theme.borderStrong
                                                }
                                                Superellipse {
                                                    anchors.centerIn: parent
                                                    width: 32
                                                    height: 32
                                                    curveDepth: width / 2
                                                    exponent: 2
                                                    fillColor: themePreset.presetSwatch
                                                    borderWidth: 1
                                                    borderColor: Theme.borderStrong

                                                    Icon {
                                                        anchors.centerIn: parent
                                                        text: themePreset.presetId === "platform"
                                                              ? Theme.platformIcon : Theme.iconCheck
                                                        color: Theme.contrastInk(themePreset.presetSwatch)
                                                        preferredSize: themePreset.presetId === "platform" ? 18 : 15
                                                        opacity: themePreset.presetId === "platform"
                                                                 || themePreset.selected ? 1 : 0
                                                    }
                                                }
                                            }
                                            DirectionAwareLabel {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                Layout.preferredHeight: Theme.scaleUi(22)
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                                text: themePreset.presetLabel
                                                color: themePreset.selected ? Theme.ink : Theme.inkMuted
                                                font.pixelSize: Theme.typeCaptionSize
                                                font.weight: themePreset.selected
                                                    ? Theme.weightDemiBold : Theme.weightMedium
                                                wrapMode: Text.WordWrap
                                                maximumLineCount: 2
                                            }
                                        }

                                        HoverHandler {
                                            id: presetHover
                                            cursorShape: Qt.PointingHandCursor
                                        }
                                        TapHandler {
                                            gesturePolicy: TapHandler.ReleaseWithinBounds
                                            onTapped: themePreset.selectPreset()
                                        }
                                    }
                                }
                            }

                            NeonSurface {
                                id: customAccentCard
                                objectName: "customAccentCard"
                                interactive: false
                                ambientNeon: false
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.preferredWidth: colorThemeLayout.columns === 2
                                    ? appearanceScroll.availableWidth * 0.39
                                    : appearanceScroll.availableWidth
                                Layout.alignment: Qt.AlignTop
                                implicitHeight: customColorContent.implicitHeight + Theme.space3 * 2
                                fillColor: Theme.surfaceMuted
                                borderWidth: Theme.strokeHairline
                                borderColor: appearanceController.colorThemeId === "custom"
                                    ? Theme.accent : Theme.borderSubtle
                                curveDepth: Theme.curveContainer

                                ColumnLayout {
                                    id: customColorContent
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.leftMargin: Theme.space3
                                    anchors.rightMargin: Theme.space3
                                    spacing: Theme.space2

                                    RowLayout {
                                        Layout.fillWidth: true
                                        layoutDirection: Theme.uiDirection
                                        spacing: Theme.space2

                                        Superellipse {
                                            Layout.preferredWidth: 30
                                            Layout.preferredHeight: 30
                                            fillColor: appearanceController.customAccentColor
                                            borderWidth: Theme.strokeHairline
                                            borderColor: appearanceController.colorThemeId === "custom"
                                                ? Theme.accent : Theme.borderStrong
                                            curveDepth: 15
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            spacing: 0
                                            DirectionAwareLabel {
                                                Layout.fillWidth: true
                                                text: qsTrId("genycaster.settings.custom_color")
                                                color: Theme.ink
                                                font.pixelSize: Theme.typeMetaSize
                                                font.weight: Theme.weightDemiBold
                                            }
                                            DirectionAwareLabel {
                                                Layout.fillWidth: true
                                                text: qsTrId("genycaster.settings.custom_color_description")
                                                color: Theme.inkMuted
                                                font.pixelSize: Theme.typeCaptionSize
                                                wrapMode: Text.Wrap
                                            }
                                        }
                                        ActionButton {
                                            compact: true
                                            quiet: true
                                            iconOnly: true
                                            iconGlyph: Theme.iconPalette
                                            text: qsTrId("genycaster.settings.custom_color")
                                            onClicked: root.customAccentStudioRequested(
                                                           appearanceController.customAccentColor)
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        layoutDirection: Theme.uiDirection
                                        spacing: Theme.space2

                                        DirectionAwareTextField {
                                            id: customAccentField
                                            Component.onCompleted: {
                                                root.accentEditor = customAccentField
                                                text = appearanceController.customAccentColor
                                            }
                                            Component.onDestruction: {
                                                if (root.accentEditor === customAccentField)
                                                    root.accentEditor = null
                                            }
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            placeholderText: qsTrId("genycaster.settings.custom_color_placeholder")
                                            Accessible.name: qsTrId("genycaster.settings.custom_color")
                                            onTextChanged: root.customColorError = false
                                            onAccepted: {
                                                Theme.beginPaletteSwitch()
                                                const applied = appearanceController.setCustomAccentColor(text)
                                                root.customColorError = !applied
                                                if (applied) text = appearanceController.customAccentColor
                                            }
                                        }
                                        ActionButton {
                                            compact: true
                                            prominent: true
                                            text: qsTrId("genycaster.composer.apply")
                                            onClicked: {
                                                Theme.beginPaletteSwitch()
                                                const applied = appearanceController.setCustomAccentColor(
                                                                    customAccentField.text)
                                                root.customColorError = !applied
                                                if (applied)
                                                    customAccentField.text = appearanceController.customAccentColor
                                            }
                                        }
                                    }
                                    DirectionAwareLabel {
                                        visible: root.customColorError
                                        Layout.fillWidth: true
                                        text: qsTrId("genycaster.settings.custom_color_invalid")
                                        color: Theme.danger
                                        font.pixelSize: Theme.typeCaptionSize
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }
                        }
                    }

                    Rectangle { Layout.columnSpan: root.contentColumns; Layout.fillWidth: true; height: 1; color: Theme.divider }

                    ColumnLayout {
                        Layout.columnSpan: root.contentColumns
                        Layout.fillWidth: true
                        spacing: Theme.space2

                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.rendering.display")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                        }

                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.scale_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.Wrap
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            columns: root.contentColumns
                            rowSpacing: Theme.space2
                            columnSpacing: Theme.space2

                            DisplayScaleControl {
                                title: qsTrId("genycaster.settings.text_size")
                                previewText: "Aa"
                                value: appearanceController.fontScale
                                from: 0.85
                                to: 1.30
                                stepSize: 0.05
                                onValueRequested: value => appearanceController.setFontScale(value)
                            }

                            DisplayScaleControl {
                                title: qsTrId("genycaster.settings.interface_size")
                                iconGlyph: Theme.iconSystem
                                value: appearanceController.interfaceScale
                                from: 0.90
                                to: 1.20
                                stepSize: 0.05
                                onValueRequested: value => appearanceController.setInterfaceScale(value)
                            }
                        }


                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.social_workspace")
                            color: Theme.ink
                            font.pixelSize: Theme.typeMetaSize
                            font.weight: Theme.weightDemiBold
                        }

                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.social_workspace_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.Wrap
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            columns: root.contentColumns
                            rowSpacing: Theme.space2
                            columnSpacing: Theme.space2

                            PanelWidthControl {
                                title: qsTrId("genycaster.settings.navigation_width")
                                description: qsTrId("genycaster.settings.navigation_width_description")
                                iconGlyph: Theme.iconSystem
                                value: appearanceController.socialNavigationWidth
                                from: 264
                                to: 460
                                stepSize: 8
                                onValueRequested: value => appearanceController.setSocialNavigationWidth(value)
                            }

                            PanelWidthControl {
                                title: qsTrId("genycaster.settings.context_sidebar_width")
                                description: qsTrId("genycaster.settings.context_sidebar_width_description")
                                iconGlyph: Theme.iconProfile
                                value: appearanceController.socialContextWidth
                                from: 304
                                to: 620
                                stepSize: 8
                                onValueRequested: value => appearanceController.setSocialContextWidth(value)
                            }
                        }

                        ActionButton {
                            Layout.alignment: Theme.rtl ? Qt.AlignRight : Qt.AlignLeft
                            compact: true
                            quiet: true
                            iconGlyph: Theme.iconRefresh
                            text: qsTrId("genycaster.settings.reset_social_layout")
                            onClicked: appearanceController.resetSocialLayout()
                        }
                    }

                    Rectangle { Layout.columnSpan: root.contentColumns; Layout.fillWidth: true; height: 1; color: Theme.divider }

                    DirectionAwareLabel {
                        Layout.columnSpan: root.contentColumns
                        visible: root.mobilePresentation
                        Layout.fillWidth: true
                        text: qsTrId("genycaster.settings.power_save")
                        color: Theme.ink
                        font.pixelSize: Theme.typeTitle3Size
                        font.weight: Theme.weightDemiBold
                    }
                    // Power Save is colocated with Reduce Motion so mobile and
                    // desktop share one discoverable animation preference group.
                    NeonSurface {
                        Layout.alignment: Qt.AlignTop
                        interactive: true
                        ambientNeon: true
                        neonStrength: Theme.neonPanelStrength
                        Layout.fillWidth: true
                        implicitHeight: energyRow.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        curveDepth: Theme.curveContainer
                        RowLayout {
                            id: energyRow
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            spacing: Theme.space3
                            layoutDirection: Theme.uiDirection
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space1
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.power_save")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeLabelSize
                                    font.weight: Theme.weightDemiBold
                                }
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.power_save_description")
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeCaptionSize
                                    wrapMode: Text.Wrap
                                }
                            }
                            GenySwitch {
                                checked: Theme.powerSave
                                onToggled: Theme.setPowerSave(checked)
                                Accessible.name: qsTrId("genycaster.settings.power_save")
                            }
                        }
                    }

                    NeonSurface {
                        Layout.alignment: Qt.AlignTop
                        interactive: true
                        ambientNeon: true
                        neonStrength: Theme.neonPanelStrength
                        Layout.fillWidth: true
                        implicitHeight: avatarMotionRow.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        curveDepth: Theme.curveContainer
                        RowLayout {
                            id: avatarMotionRow
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            spacing: Theme.space3
                            layoutDirection: Theme.uiDirection
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space1
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.animate_avatars")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeLabelSize
                                    font.weight: Theme.weightDemiBold
                                }
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.animate_avatars_description")
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeCaptionSize
                                    wrapMode: Text.Wrap
                                }
                            }
                            GenySwitch {
                                checked: Theme.animateAvatars
                                onToggled: Theme.setAnimateAvatars(checked)
                                Accessible.name: qsTrId("genycaster.settings.animate_avatars")
                            }
                        }
                    }

                    // Persisted device preference for inline animated emoji. This
                    // switch controls both Lottie and sprite playback, unlike
                    // the separate avatar-GIF preference above.
                    NeonSurface {
                        Layout.alignment: Qt.AlignTop
                        interactive: true
                        ambientNeon: true
                        neonStrength: Theme.neonPanelStrength
                        Layout.fillWidth: true
                        implicitHeight: emojiMotionRow.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        curveDepth: Theme.curveContainer
                        RowLayout {
                            id: emojiMotionRow
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            spacing: Theme.space3
                            layoutDirection: Theme.uiDirection
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space1
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.animate_emoji")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeLabelSize
                                    font.weight: Theme.weightDemiBold
                                }
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.animate_emoji_description")
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeCaptionSize
                                    wrapMode: Text.Wrap
                                }
                            }
                            GenySwitch {
                                checked: Theme.animateEmoji
                                onToggled: Theme.setAnimateEmoji(checked)
                                Accessible.name: qsTrId("genycaster.settings.animate_emoji")
                            }
                        }
                    }

                    NeonSurface {
                        Layout.alignment: Qt.AlignTop
                        interactive: true
                        ambientNeon: true
                        neonStrength: Theme.neonPanelStrength
                        Layout.fillWidth: true
                        implicitHeight: reduceMotionRow.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        curveDepth: Theme.curveContainer
                        RowLayout {
                            id: reduceMotionRow
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            layoutDirection: Theme.uiDirection
                            spacing: Theme.space3
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space1
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.reduce_motion")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeLabelSize
                                    font.weight: Theme.weightDemiBold
                                }
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.reduce_motion_description")
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeCaptionSize
                                    wrapMode: Text.Wrap
                                }
                            }
                            GenySwitch {
                                checked: appearanceController.reduceMotion
                                Accessible.name: qsTrId("genycaster.settings.reduce_motion")
                                Accessible.description: qsTrId("genycaster.settings.reduce_motion_description")
                                onToggled: appearanceController.setReduceMotion(checked)
                            }
                        }
                    }

                    // GPU edge reflections are optional and independent from
                    // reduced motion. Energy-saving mode suspends the shader.
                    NeonSurface {
                        Layout.alignment: Qt.AlignTop
                        interactive: true
                        ambientNeon: true
                        neonStrength: Theme.neonPanelStrength
                        Layout.fillWidth: true
                        implicitHeight: neonEffectsRow.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        curveDepth: Theme.curveContainer
                        RowLayout {
                            id: neonEffectsRow
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            spacing: Theme.space3
                            layoutDirection: Theme.uiDirection
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space1
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.neon_effects")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeLabelSize
                                    font.weight: Theme.weightDemiBold
                                }
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.neon_effects_description")
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeCaptionSize
                                    wrapMode: Text.Wrap
                                }
                            }
                            GenySwitch {
                                checked: Theme.neonPreferences.enabled
                                onToggled: Theme.setNeonEnabled(checked)
                                Accessible.name: qsTrId("genycaster.settings.neon_effects")
                                Accessible.description: qsTrId("genycaster.settings.neon_effects_description")
                            }
                        }
                    }

                    // Content-aware chromatic reflections are a separate
                    // choice from the basic NEON outline. The shared capture
                    // remains disabled in battery-saving or reduced-transparency
                    // mode, so no extra per-control GPU work is introduced.
                    NeonSurface {
                        Layout.alignment: Qt.AlignTop
                        objectName: "settingsChromaticReflections"
                        Layout.fillWidth: true
                        interactive: true
                        ambientNeon: true
                        fillColor: Theme.surfaceMuted
                        curveDepth: Theme.curveContainer
                        implicitHeight: reflectionOptions.implicitHeight + Theme.space3 * 2

                        ColumnLayout {
                            id: reflectionOptions
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            spacing: Theme.space3

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space3
                                layoutDirection: Theme.uiDirection

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: Theme.space1
                                    DirectionAwareLabel {
                                        Layout.fillWidth: true
                                        text: qsTrId("genycaster.settings.chromatic_reflections")
                                        color: Theme.ink
                                        font.pixelSize: Theme.typeLabelSize
                                        font.weight: Theme.weightDemiBold
                                    }
                                    DirectionAwareLabel {
                                        Layout.fillWidth: true
                                        text: qsTrId("genycaster.settings.chromatic_reflections_description")
                                        color: Theme.inkMuted
                                        font.pixelSize: Theme.typeCaptionSize
                                        wrapMode: Text.Wrap
                                    }
                                }
                                GenySwitch {
                                    checked: Theme.reflectionPreferences.enabled
                                    enabled: Theme.neonEnabled
                                    onToggled: Theme.setReflectionsEnabled(checked)
                                    Accessible.name: qsTrId("genycaster.settings.chromatic_reflections")
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space1
                                enabled: Theme.neonEnabled && Theme.reflectionPreferences.enabled
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.reflection_intensity")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeCaptionSize
                                    font.weight: Theme.weightDemiBold
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Theme.space2
                                    layoutDirection: Qt.LeftToRight
                                    GenySlider {
                                        objectName: "chromaticReflectionIntensity"
                                        Layout.fillWidth: true
                                        compact: true
                                        from: 0
                                        to: 100
                                        stepSize: 5
                                        snapMode: Slider.SnapAlways
                                        value: Math.round(Theme.reflectionIntensity * 100)
                                        activeColor: Theme.accent
                                        onMoved: Theme.setReflectionIntensity(value / 100)
                                        Accessible.name: qsTrId("genycaster.settings.reflection_intensity")
                                    }
                                    Label {
                                        text: LocaleFormat.formatInteger(Math.round(Theme.reflectionIntensity * 100)) + "%"
                                        color: Theme.inkMuted
                                        font.pixelSize: Theme.typeCaptionSize
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space3
                                layoutDirection: Theme.uiDirection
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.reduce_reflection_transparency")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeCaptionSize
                                    wrapMode: Text.Wrap
                                }
                                GenySwitch {
                                    checked: Theme.reduceTransparency
                                    onToggled: Theme.setReduceTransparency(checked)
                                    Accessible.name: qsTrId("genycaster.settings.reduce_reflection_transparency")
                                }
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.columnSpan: root.contentColumns
                        Layout.fillWidth: true
                        visible: Qt.platform.os !== "android" && Qt.platform.os !== "ios"
                        spacing: Theme.space2

                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.miniapp.presentation_title")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.miniapp.presentation_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.Wrap
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            columns: width >= 620 ? 4 : 2
                            rowSpacing: Theme.space2
                            columnSpacing: Theme.space2

                            Repeater {
                                model: [
                                    { id: "window", title: qsTrId("genycaster.miniapp.mode_window") },
                                    { id: "bottom", title: qsTrId("genycaster.miniapp.mode_bottom") },
                                    { id: "left", title: qsTrId("genycaster.miniapp.mode_left") },
                                    { id: "right", title: qsTrId("genycaster.miniapp.mode_right") }
                                ]

                                delegate: Superellipse {
                                    id: presentationCard
                                    required property var modelData
                                    readonly property bool selected: miniAppHost.presentationMode === String(modelData.id)
                                    readonly property string modeId: String(modelData.id)
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 146
                                    fillColor: selected ? Theme.primarySurface : Theme.surfaceMuted
                                    borderWidth: selected ? Theme.strokeEmphasis : Theme.strokeHairline
                                    borderColor: selected ? Theme.accent : Theme.borderSubtle
                                    curveDepth: Theme.curveContainer
                                    elevation: selected ? Theme.elevationControl : Theme.elevationNone

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: Theme.space2
                                        spacing: Theme.space2

                                        MiniAppPresentationPreview {
                                            Layout.fillWidth: true
                                            Layout.fillHeight: true
                                            Layout.minimumHeight: 96
                                            mode: presentationCard.modeId
                                            selected: presentationCard.selected
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: Theme.space1
                                            layoutDirection: Theme.uiDirection

                                            Superellipse {
                                                Layout.preferredWidth: 8
                                                Layout.preferredHeight: 8
                                                fillColor: presentationCard.selected ? Theme.accent : Theme.borderStrong
                                                borderWidth: 0
                                                curveDepth: 4
                                            }

                                            DirectionAwareLabel {
                                                Layout.fillWidth: true
                                                text: String(presentationCard.modelData.title || "")
                                                color: presentationCard.selected ? Theme.accent : Theme.ink
                                                font.pixelSize: Theme.typeCaptionSize
                                                font.weight: Theme.weightDemiBold
                                                horizontalAlignment: Text.AlignHCenter
                                                elide: Text.ElideRight
                                            }

                                            Item { Layout.preferredWidth: 8 }
                                        }
                                    }

                                    TapHandler {
                                        onTapped: miniAppHost.setPresentationMode(presentationCard.modeId)
                                    }
                                    Accessible.role: Accessible.Button
                                    Accessible.name: String(modelData.title || "")
                                    Accessible.checked: selected
                                }
                            }
                        }
                    }

                    Item { Layout.preferredHeight: Theme.space4 }
                }
            }
                }
            }

            Loader {
                id: localePage
                active: (!root.mobilePresentation || !root.mobileIndexOpen) && root.currentSection === 1
                asynchronous: false
                sourceComponent: Component {
            ScrollView {
                id: localeScroll
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                ScrollBar.vertical: GenyScrollBar {}

                ColumnLayout {
                    width: localeScroll.availableWidth
                    spacing: Theme.space4

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space1
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.language_region")
                            color: Theme.ink
                            font.pixelSize: Theme.typeTitle2Size
                            font.weight: Theme.weightBold
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.locale.regional_format_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeMetaSize
                            wrapMode: Text.Wrap
                        }
                    }


                    GridLayout {
                        id: localeGrid
                        Layout.fillWidth: true
                        columns: root.contentColumns
                        layoutDirection: Theme.uiDirection
                        columnSpacing: Theme.space3
                        rowSpacing: Theme.space3

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space1
                            DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.language"); color: Theme.ink; font.pixelSize: Theme.typeLabelSize; font.weight: Theme.weightDemiBold }
                            GenyComboBox {
                                Layout.fillWidth: true
                                model: localizationController.availableLanguages
                                textRole: "label"
                                currentIndex: root.indexFor(model, localizationController.languageTag)
                                onActivated: index => localizationController.setLanguageTag(String(model[index].id))
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space1
                            DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.regional_format"); color: Theme.ink; font.pixelSize: Theme.typeLabelSize; font.weight: Theme.weightDemiBold }
                            GenyComboBox {
                                Layout.fillWidth: true
                                model: localizationController.availableRegionalLocales
                                textRole: "label"
                                currentIndex: root.indexFor(model, localizationController.regionalLocaleTag)
                                onActivated: index => localizationController.setRegionalLocaleTag(String(model[index].id))
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space1
                            DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.calendar"); color: Theme.ink; font.pixelSize: Theme.typeLabelSize; font.weight: Theme.weightDemiBold }
                            GenyComboBox {
                                Layout.fillWidth: true
                                model: localizationController.availableCalendars
                                textRole: "label"
                                currentIndex: root.indexFor(model, localizationController.calendarId)
                                onActivated: index => localizationController.setCalendarId(String(model[index].id))
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space1
                            DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.timestamp_display"); color: Theme.ink; font.pixelSize: Theme.typeLabelSize; font.weight: Theme.weightDemiBold }
                            GenyComboBox {
                                Layout.fillWidth: true
                                model: localizationController.availableTimestampDisplayModes
                                textRole: "label"
                                currentIndex: root.indexFor(model, localizationController.timestampDisplayMode)
                                onActivated: index => localizationController.setTimestampDisplayMode(String(model[index].id))
                            }
                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                text: qsTrId("genycaster.locale.timestamp_display_description")
                                color: Theme.inkSubtle
                                font.pixelSize: Theme.typeCaptionSize
                                wrapMode: Text.Wrap
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space1
                            DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.time_zone"); color: Theme.ink; font.pixelSize: Theme.typeLabelSize; font.weight: Theme.weightDemiBold }
                            GenyComboBox {
                                Layout.fillWidth: true
                                popupMaximumWidth: Math.max(680, width * 1.5)
                                model: localizationController.availableTimeZones
                                textRole: "label"
                                currentIndex: root.indexFor(model, localizationController.timeZoneId)
                                onActivated: index => localizationController.setTimeZoneId(String(model[index].id))
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space1
                            DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.currency"); color: Theme.ink; font.pixelSize: Theme.typeLabelSize; font.weight: Theme.weightDemiBold }
                            GenyComboBox {
                                Layout.fillWidth: true
                                model: localizationController.availableCurrencies
                                textRole: "label"
                                currentIndex: root.indexFor(model, localizationController.currencyCode)
                                onActivated: index => localizationController.setCurrencyCode(String(model[index].id))
                            }
                        }
                    }

                    Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space2
                        DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.additional_currencies"); color: Theme.ink; font.pixelSize: Theme.typeLabelSize; font.weight: Theme.weightDemiBold }
                        DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.additional_currencies_description"); color: Theme.inkMuted; font.pixelSize: Theme.typeCaptionSize; wrapMode: Text.Wrap }
                        RowLayout {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            spacing: Theme.space2
                            GenyComboBox {
                                id: additionalCurrencyBox
                                Layout.fillWidth: true
                                model: localizationController.availableCurrencies
                                textRole: "label"
                                currentIndex: 0
                            }
                            ActionButton {
                                compact: true
                                text: qsTrId("genycaster.locale.add_currency")
                                enabled: additionalCurrencyBox.currentIndex > 0
                                         && Boolean(additionalCurrencyBox.model[additionalCurrencyBox.currentIndex].additional)
                                         && !localizationController.additionalCurrencyEnabled(String(additionalCurrencyBox.model[additionalCurrencyBox.currentIndex].id))
                                onClicked: {
                                    localizationController.toggleAdditionalCurrencyCode(String(additionalCurrencyBox.model[additionalCurrencyBox.currentIndex].id))
                                    additionalCurrencyBox.currentIndex = 0
                                }
                            }
                        }
                        Flow {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            spacing: Theme.space1
                            Repeater {
                                model: localizationController.additionalCurrencyCodes
                                delegate: ActionButton {
                                    required property string modelData
                                    compact: true
                                    quiet: true
                                    text: modelData
                                    iconGlyph: Theme.iconClose
                                    onClicked: localizationController.toggleAdditionalCurrencyCode(modelData)
                                }
                            }
                        }
                        DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.currency_formatting_only"); color: Theme.inkSubtle; font.pixelSize: Theme.typeCaptionSize; wrapMode: Text.Wrap }
                    }

                    Superellipse {
                        Layout.fillWidth: true
                        implicitHeight: previewColumn.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        curveDepth: Theme.curveContainer
                        ColumnLayout {
                            id: previewColumn
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            spacing: Theme.space1
                            DirectionAwareLabel { Layout.fillWidth: true; text: qsTrId("genycaster.locale.preview"); color: Theme.ink; font.pixelSize: Theme.typeMetaSize; font.weight: Theme.weightDemiBold }
                            DirectionAwareLabel { Layout.fillWidth: true; text: LocaleFormat.formatTimestamp(Date.now(), "long"); color: Theme.inkMuted; font.pixelSize: Theme.typeMetaSize; wrapMode: Text.Wrap }
                            DirectionAwareLabel { Layout.fillWidth: true; text: LocaleFormat.formatNumber(1234567.89, 2); color: Theme.inkMuted; font.pixelSize: Theme.typeMetaSize }
                            DirectionAwareLabel { Layout.fillWidth: true; text: LocaleFormat.formatMonetaryUnit(1234.56, localizationController.effectiveCurrencyCode, 2); color: Theme.inkMuted; font.pixelSize: Theme.typeMetaSize }
                        }
                    }

                    Item { Layout.preferredHeight: Theme.space4 }
                }
            }
                }
            }

            Loader {
                id: marketPage
                active: (!root.mobilePresentation || !root.mobileIndexOpen) && root.currentSection === 2
                asynchronous: false
                sourceComponent: Component {
            ScrollView {
                id: marketScroll
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                ScrollBar.vertical: GenyScrollBar {}

                ColumnLayout {
                    width: marketScroll.availableWidth
                    spacing: Theme.space4

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space1
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.market_pulse")
                            color: Theme.ink
                            font.pixelSize: Theme.typeTitle2Size
                            font.weight: Theme.weightBold
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.market_pulse_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeMetaSize
                            wrapMode: Text.Wrap
                        }
                    }

                    // Pro eligibility is server-verified against the current
                    // 30-day paid subscription, not a wallet's GENY balance.
                    Superellipse {
                        id: marketProCard
                        objectName: "genyProMarketQuota"
                        Layout.fillWidth: true
                        implicitHeight: proQuotaRow.implicitHeight + Theme.space3 * 2
                        fillColor: root.marketProEligible
                            ? Theme.primarySurface : Theme.surfaceMuted
                        borderWidth: Theme.strokeHairline
                        borderColor: root.marketProEligible
                            ? Theme.accent : Theme.borderSubtle
                        curveDepth: Theme.curveContainer

                        RowLayout {
                            id: proQuotaRow
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            layoutDirection: Theme.uiDirection
                            spacing: Theme.space3

                            Superellipse {
                                Layout.preferredWidth: Theme.scaleUi(36)
                                Layout.preferredHeight: Layout.preferredWidth
                                fillColor: root.marketProEligible
                                    ? Theme.primarySurface : Theme.surfaceRaised
                                borderWidth: Theme.strokeHairline
                                borderColor: root.marketProEligible
                                    ? Theme.accent : Theme.borderMuted
                                curveDepth: Theme.curveControl
                                Icon {
                                    anchors.centerIn: parent
                                    text: Theme.iconCheck
                                    preferredSize: Theme.iconSizeSmall
                                    color: root.marketProEligible
                                        ? Theme.accent : Theme.textTertiary
                                }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                spacing: Theme.space1
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: root.marketProEligible ? "GenyCaster PRO" : "GENY"
                                    font.pixelSize: Theme.typeLabelSize
                                    font.weight: Theme.weightBold
                                    color: root.marketProEligible
                                        ? Theme.accent : Theme.ink
                                }
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: LocaleFormat.formatInteger(root.enabledMarketCount)
                                        + " / " + LocaleFormat.formatInteger(root.marketAssetLimit)
                                        + " · " + qsTrId("genycaster.pro.monthly_price").arg(
                                            Number(root.proEntitlements.monthly_usd_cents || 0) > 0
                                                ? (Number(root.proEntitlements.monthly_usd_cents) / 100).toFixed(2)
                                                : "—")
                                    font.pixelSize: Theme.typeCaptionSize
                                    color: Theme.textSecondary
                                    wrapMode: Text.Wrap
                                }
                            }
                            ActionButton {
                                compact: true
                                iconOnly: true
                                quiet: true
                                iconGlyph: Theme.iconRefresh
                                text: qsTrId("genycaster.profile.refresh")
                                onClicked: {
                                    if (openProofConnections) openProofConnections.fetchProEntitlements(true)
                                }
                            }
                        }
                    }

                    Superellipse {
                        Layout.fillWidth: true
                        implicitHeight: sourceRow.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        curveDepth: Theme.curveContainer
                        RowLayout {
                            id: sourceRow
                            anchors.fill: parent
                            anchors.margins: Theme.space3
                            layoutDirection: Theme.uiDirection
                            spacing: Theme.space2
                            Superellipse {
                                Layout.preferredWidth: 9
                                Layout.preferredHeight: 9
                                fillColor: liveInsights.marketRefreshing ? Theme.warning
                                           : liveInsights.providerAvailable ? Theme.positive : Theme.inkDisabled
                                curveDepth: 4.5
                                exponent: 2.01
                            }
                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                text: liveInsights.marketStatus
                                color: Theme.inkMuted
                                font.pixelSize: Theme.typeCaptionSize
                                wrapMode: Text.Wrap
                            }
                            ActionButton {
                                compact: true
                                quiet: true
                                iconOnly: true
                                iconGlyph: Theme.iconRefresh
                                text: qsTrId("genycaster.profile.refresh")
                                enabled: liveInsights.providerAvailable && !liveInsights.marketRefreshing
                                onClicked: liveInsights.refreshMarket()
                            }
                        }
                    }

                    Superellipse {
                        Layout.fillWidth: true
                        implicitHeight: precisionContent.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        borderWidth: Theme.strokeHairline
                        borderColor: Theme.borderSubtle
                        curveDepth: Theme.curveContainer

                        ColumnLayout {
                            id: precisionContent
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: Theme.space3
                            anchors.rightMargin: Theme.space3
                            spacing: Theme.space2

                            RowLayout {
                                Layout.fillWidth: true
                                layoutDirection: Theme.uiDirection
                                spacing: Theme.space2
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    DirectionAwareLabel {
                                        Layout.fillWidth: true
                                        text: qsTrId("genycaster.settings.market_price_precision")
                                        color: Theme.ink
                                        font.pixelSize: Theme.typeLabelSize
                                        font.weight: Theme.weightDemiBold
                                    }
                                    DirectionAwareLabel {
                                        Layout.fillWidth: true
                                        text: qsTrId("genycaster.settings.market_price_precision_description")
                                        color: Theme.inkMuted
                                        font.pixelSize: Theme.typeCaptionSize
                                        wrapMode: Text.Wrap
                                    }
                                }
                                Label {
                                    LayoutMirroring.enabled: false
                                    text: LocaleFormat.formatInteger(liveInsights.marketPriceDecimals)
                                    color: Theme.accent
                                    font.family: Theme.fontFamilyForText(text)
                                    font.pixelSize: Theme.typeTitle3Size
                                    font.weight: Theme.weightBold
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                layoutDirection: Qt.LeftToRight
                                spacing: Theme.space2

                                Label {
                                    text: "2"
                                    color: Theme.inkSubtle
                                    font.family: Theme.fontFamilyForText(text)
                                    font.pixelSize: Theme.typeCaptionSize
                                }

                                Slider {
                                    id: marketPrecisionSlider
                                    Layout.fillWidth: true
                                    from: 2
                                    to: 12
                                    stepSize: 1
                                    snapMode: Slider.SnapAlways
                                    value: 8
                                    Accessible.name: qsTrId("genycaster.settings.market_price_precision")
                                    Component.onCompleted: value = liveInsights.marketPriceDecimals
                                    onMoved: liveInsights.setMarketPriceDecimals(Math.round(value))

                                    Connections {
                                        target: liveInsights
                                        function onMarketPriceDecimalsChanged() {
                                            if (!marketPrecisionSlider.pressed)
                                                marketPrecisionSlider.value = liveInsights.marketPriceDecimals
                                        }
                                    }

                                    background: Item {
                                        x: marketPrecisionSlider.leftPadding
                                        y: Math.round((marketPrecisionSlider.height - height) / 2)
                                        width: marketPrecisionSlider.availableWidth
                                        height: 12

                                        Superellipse {
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: parent.width
                                            height: 5
                                            fillColor: Theme.surfaceRaised
                                            borderWidth: Theme.strokeHairline
                                            borderColor: Theme.borderSubtle
                                            curveDepth: 2.5
                                        }

                                        Superellipse {
                                            anchors.left: parent.left
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: Math.max(5, parent.width * marketPrecisionSlider.visualPosition)
                                            height: 5
                                            fillColor: Theme.accent
                                            curveDepth: 2.5
                                        }
                                    }

                                    handle: Superellipse {
                                        x: marketPrecisionSlider.leftPadding
                                           + marketPrecisionSlider.visualPosition
                                             * (marketPrecisionSlider.availableWidth - width)
                                        y: Math.round((marketPrecisionSlider.height - height) / 2)
                                        width: 22
                                        height: 22
                                        fillColor: marketPrecisionSlider.pressed
                                                   ? Theme.primaryFillHover : Theme.primaryFill
                                        borderWidth: 2
                                        borderColor: Theme.surfaceElevated
                                        curveDepth: 11
                                        elevation: Theme.elevationControl
                                        scale: marketPrecisionSlider.pressed ? 1.08 : 1.0
                                        Behavior on scale {
                                            NumberAnimation {
                                                duration: Theme.reduceMotion ? 0 : Theme.motionFast
                                                easing.type: Easing.OutCubic
                                            }
                                        }
                                    }
                                }

                                Label {
                                    text: "12"
                                    color: Theme.inkSubtle
                                    font.family: Theme.fontFamilyForText(text)
                                    font.pixelSize: Theme.typeCaptionSize
                                }
                            }

                            Superellipse {
                                Layout.fillWidth: true
                                implicitHeight: 42
                                fillColor: Theme.surfaceRaised
                                borderWidth: Theme.strokeHairline
                                borderColor: Theme.borderSubtle
                                curveDepth: Theme.curveCompact

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.space2
                                    anchors.rightMargin: Theme.space2
                                    spacing: Theme.space2
                                    layoutDirection: Theme.uiDirection

                                    DirectionAwareLabel {
                                        Layout.fillWidth: true
                                        text: root.marketPrice(0.000000123456)
                                        color: Theme.ink
                                        font.pixelSize: Theme.typeLabelSize
                                        font.weight: Theme.weightDemiBold
                                    }

                                    DirectionAwareLabel {
                                        text: LocaleFormat.formatInteger(
                                                  liveInsights.marketPriceDecimals)
                                        color: Theme.accent
                                        font.pixelSize: Theme.typeCaptionSize
                                        font.weight: Theme.weightBold
                                    }
                                }
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space2
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.market_assets")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.market_assets_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.Wrap
                        }

                        Repeater {
                            model: liveInsights.marketCatalog
                            delegate: Superellipse {
                                id: marketAssetDelegate
                                required property var modelData
                                required property int index
                                readonly property var quote: root.marketSnapshotForKey(modelData.key)
                                readonly property string logoSource: String(quote.imageSource || modelData.imageSource || "")
                                readonly property bool quoted: Boolean(quote.available)
                                Layout.fillWidth: true
                                implicitHeight: assetRow.implicitHeight + Theme.space2 * 2
                                fillColor: Theme.surfaceRaised
                                borderWidth: Theme.strokeHairline
                                borderColor: Theme.borderSubtle
                                curveDepth: Theme.curveControl

                                RowLayout {
                                    id: assetRow
                                    anchors.fill: parent
                                    anchors.margins: Theme.space2
                                    layoutDirection: Theme.uiDirection
                                    spacing: Theme.space2

                                    MarketAssetIcon {
                                        Layout.preferredWidth: 46
                                        Layout.preferredHeight: 46
                                        asset: ({
                                            symbol: modelData.symbol,
                                            name: modelData.name,
                                            imageSource: marketAssetDelegate.logoSource
                                        })
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 1
                                        DirectionAwareLabel {
                                            Layout.fillWidth: true
                                            text: String(modelData.name || modelData.symbol || "Token")
                                            color: Theme.ink
                                            font.pixelSize: Theme.typeMetaSize
                                            font.weight: Theme.weightDemiBold
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            LayoutMirroring.enabled: false
                                            text: String(modelData.symbol || "TOKEN")
                                                  + (String(modelData.network || "").length > 0 ? " · " + String(modelData.network).toUpperCase() : "")
                                                  + (String(modelData.address || "").length > 0 ? " · " + String(modelData.address) : "")
                                            color: Theme.inkSubtle
                                            font.family: Theme.latinFontFamily
                                            font.pixelSize: Theme.typeCaptionSize
                                            horizontalAlignment: Text.AlignLeft
                                            elide: Text.ElideMiddle
                                        }
                                    }

                                    ColumnLayout {
                                        visible: marketAssetDelegate.quoted
                                        Layout.preferredWidth: 104
                                        spacing: 0
                                        Label {
                                            Layout.fillWidth: true
                                            LayoutMirroring.enabled: false
                                            text: root.marketPrice(marketAssetDelegate.quote.priceUsd)
                                            color: Theme.ink
                                            font.family: Theme.fontFamilyForText(text)
                                            font.pixelSize: Theme.typeCaptionSize
                                            font.weight: Theme.weightDemiBold
                                            horizontalAlignment: Text.AlignRight
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            LayoutMirroring.enabled: false
                                            text: root.marketChange(marketAssetDelegate.quote.change24h)
                                            color: Number(marketAssetDelegate.quote.change24h || 0) >= 0 ? Theme.positive : Theme.negative
                                            font.family: Theme.fontFamilyForText(text)
                                            font.pixelSize: Math.max(9, Theme.typeCaptionSize - 1)
                                            horizontalAlignment: Text.AlignRight
                                        }
                                    }

                                    ColumnLayout {
                                        spacing: 0
                                        ActionButton {
                                            compact: true
                                            quiet: true
                                            iconOnly: true
                                            iconGlyph: Theme.iconChevronUp
                                            enabled: index > 0
                                            text: qsTrId("genycaster.settings.move_asset_up")
                                            onClicked: liveInsights.moveAsset(String(modelData.key), -1)
                                        }
                                        ActionButton {
                                            compact: true
                                            quiet: true
                                            iconOnly: true
                                            iconGlyph: Theme.iconChevronDown
                                            enabled: index + 1 < liveInsights.marketCatalog.length
                                            text: qsTrId("genycaster.settings.move_asset_down")
                                            onClicked: liveInsights.moveAsset(String(modelData.key), 1)
                                        }
                                    }

                                    ActionButton {
                                        visible: Boolean(modelData.custom)
                                        compact: true
                                        quiet: true
                                        iconOnly: true
                                        iconGlyph: Theme.iconTrash
                                        text: qsTrId("genycaster.settings.remove_market_asset")
                                        onClicked: liveInsights.removeCustomToken(String(modelData.key))
                                    }

                                    GenySwitch {
                                        checked: Boolean(modelData.enabled)
                                        enabled: Boolean(modelData.enabled)
                                            || root.enabledMarketCount < root.marketAssetLimit
                                        Accessible.name: String(modelData.name || modelData.symbol || "Token")
                                        onToggled: liveInsights.setAssetEnabled(String(modelData.key), checked)
                                    }
                                }
                            }
                        }
                    }

                    Rectangle { Layout.fillWidth: true; height: 1; color: Theme.divider }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space2
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.add_market_token")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.add_market_token_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.Wrap
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            spacing: Theme.space2
                            GenyComboBox {
                                id: tokenNetworkBox
                                Layout.preferredWidth: Math.min(180, marketScroll.availableWidth * 0.30)
                                model: [{ id: "base", label: "Base" }, { id: "eth", label: "Ethereum" }]
                                textRole: "label"
                            }
                            DirectionAwareTextField {
                                id: tokenAddressField
                                Layout.fillWidth: true
                                placeholderText: qsTrId("genycaster.settings.contract_address_placeholder")
                                onTextChanged: root.marketInputError = false
                            }
                            ActionButton {
                                compact: true
                                iconGlyph: Theme.iconPlus
                                text: qsTrId("genycaster.settings.add_market_token")
                                enabled: root.marketProEligible
                                    ? root.enabledMarketCount < root.marketAssetLimit
                                    : true
                                onClicked: {
                                    if (root.enabledMarketCount >= root.marketAssetLimit) {
                                        marketProNotice.open()
                                        return
                                    }
                                    const network = String(tokenNetworkBox.model[tokenNetworkBox.currentIndex].id)
                                    const added = liveInsights.addCustomToken(network, tokenAddressField.text)
                                    root.marketInputError = !added
                                    if (added)
                                        tokenAddressField.clear()
                                }
                            }
                        }
                        // Construct the limit notice only when required. The
                        // old Label.visible binding could loop while the
                        // catalog and its parent layout were recalculating.
                        Loader {
                            Layout.fillWidth: true
                            active: !root.marketProEligible
                                    && root.enabledMarketCount >= root.marketAssetLimit
                            visible: active
                            sourceComponent: Component {
                                DirectionAwareLabel {
                                    text: qsTrId("genycaster.pro.market_pulse_hint")
                                    color: Theme.proAccent
                                    font.pixelSize: Theme.typeCaptionSize
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                        DirectionAwareLabel {
                            visible: root.marketInputError
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.invalid_market_token")
                            color: Theme.danger
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.Wrap
                        }
                    }

                    Item { Layout.preferredHeight: Theme.space4 }
                }
            }
                }
            }

            Loader {
                id: readSettingsPage
                active: (!root.mobilePresentation || !root.mobileIndexOpen) && root.currentSection === 3
                asynchronous: false
                sourceComponent: Component {
            ScrollView {
                id: readSettingsScroll
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                ScrollBar.vertical: GenyScrollBar {}

                PreferenceGrid {
                    width: readSettingsScroll.availableWidth
                    rowSpacing: Theme.space3

                    ColumnLayout {
                        Layout.columnSpan: root.contentColumns
                        Layout.fillWidth: true
                        spacing: 2
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.content_loading")
                            color: Theme.ink
                            font.pixelSize: Theme.typeTitle3Size
                            font.weight: Theme.weightBold
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.content_loading_description")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeMetaSize
                            lineHeight: Theme.typeMetaLineHeight
                            wrapMode: Text.Wrap
                        }
                    }

                    ActionButton {
                        Layout.columnSpan: root.contentColumns
                        visible: root.mobilePresentation
                        Layout.fillWidth: true
                        iconGlyph: Theme.iconCloud
                        alignStart: true
                        text: qsTrId("genycaster.nodes.title")
                        onClicked: root.currentSection = 6
                    }

                    Superellipse {
                        Layout.columnSpan: root.contentColumns
                        Layout.fillWidth: true
                        implicitHeight: dataStorageEntryContent.implicitHeight + Theme.space2 * 2
                        fillColor: dataStorageEntryHover.hovered ? Theme.primarySurface : Theme.surfaceMuted
                        borderWidth: Theme.strokeHairline
                        borderColor: dataStorageEntryHover.hovered ? Theme.borderStrong : Theme.borderMuted
                        curveDepth: Theme.curveContainer

                        RowLayout {
                            id: dataStorageEntryContent
                            anchors.fill: parent
                            anchors.margins: Theme.space2
                            layoutDirection: Theme.uiDirection
                            spacing: Theme.space2

                            Superellipse {
                                Layout.preferredWidth: 36
                                Layout.preferredHeight: 36
                                fillColor: Theme.surfaceElevated
                                curveDepth: Theme.curveCompact
                                Icon { anchors.centerIn: parent; text: Theme.iconDownload; color: Theme.accent; preferredSize: Theme.iconSizeSmall }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.storage.title")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeLabelSize
                                    font.weight: Theme.weightDemiBold
                                }
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.storage.settings_entry_description")
                                    color: Theme.inkMuted
                                    font.pixelSize: Theme.typeCaptionSize
                                    wrapMode: Text.Wrap
                                }
                            }

                            ColumnLayout {
                                spacing: 0
                                Layout.alignment: Qt.AlignVCenter
                                DirectionAwareLabel {
                                    text: root.formatStorageUsage(dataStorage.cacheUsageBytes)
                                    color: Theme.accent
                                    font.pixelSize: Theme.typeCaptionSize
                                    font.weight: Theme.weightBold
                                    forceLeftToRight: true
                                }
                                Icon {
                                    Layout.alignment: Qt.AlignHCenter
                                    text: Theme.rtl ? Theme.iconArrowLeft : Theme.iconArrowRight
                                    color: Theme.inkSubtle
                                    preferredSize: Theme.iconSizeSmall
                                }
                            }
                        }

                        HoverHandler { id: dataStorageEntryHover; cursorShape: Qt.PointingHandCursor }
                        TapHandler {
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onTapped: root.dataStorageRequested()
                        }
                    }

                    ReadRangeCard {
                        Layout.fillHeight: root.contentColumns > 1
                        titleText: qsTrId("genycaster.settings.posts_per_refresh")
                        descriptionText: qsTrId("genycaster.settings.posts_per_refresh_description")
                        iconGlyph: Theme.iconRefresh
                        value: presentationBridge.feedPageSize
                        fromValue: 1
                        toValue: 100
                        onValueRequested: value => presentationBridge.setFeedPageSize(value)
                    }

                    ReadRangeCard {
                        Layout.fillHeight: root.contentColumns > 1
                        titleText: qsTrId("genycaster.settings.context_hydration_limit")
                        descriptionText: qsTrId("genycaster.settings.context_hydration_limit_description")
                        iconGlyph: Theme.iconComment
                        value: presentationBridge.contextHydrationLimit
                        fromValue: 1
                        toValue: 100
                        onValueRequested: value => presentationBridge.setContextHydrationLimit(value)
                    }

                    Rectangle { Layout.columnSpan: root.contentColumns; Layout.fillWidth: true; height: 1; color: Theme.divider }

                    ReadToggleCard {
                        titleText: qsTrId("genycaster.settings.buffer_new_posts")
                        descriptionText: qsTrId("genycaster.settings.buffer_new_posts_description")
                        iconGlyph: Theme.iconRefresh
                        checked: presentationBridge.bufferNewPosts
                        onCheckedRequested: checked => presentationBridge.setBufferNewPosts(checked)
                    }

                    ReadToggleCard {
                        titleText: qsTrId("genycaster.settings.link_preview_prefetch")
                        descriptionText: qsTrId("genycaster.settings.link_preview_prefetch_description")
                        iconGlyph: Theme.iconLink
                        checked: presentationBridge.linkPreviewPrefetchEnabled
                        onCheckedRequested: checked => presentationBridge.setLinkPreviewPrefetchEnabled(checked)
                    }

                }
            }
                }
            }

            Loader {
                id: updatesPage
                active: (!root.mobilePresentation || !root.mobileIndexOpen) && root.currentSection === 4
                asynchronous: false
                sourceComponent: Component {
            ScrollView {
                id: updatesScroll
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                ScrollBar.vertical: GenyScrollBar {}

                PreferenceGrid {
                    width: updatesScroll.availableWidth

                    ColumnLayout {
                        Layout.columnSpan: root.contentColumns
                        Layout.fillWidth: true
                        spacing: Theme.space1
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.app_updates")
                            color: Theme.ink
                            font.pixelSize: Theme.typeTitle2Size
                            font.weight: Theme.weightBold
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            layoutDirection: Theme.uiDirection
                            spacing: Theme.space2
                            DirectionAwareLabel {
                                objectName: "settingsBetaReleaseLabel"
                                text: qsTrId("genycaster.update.version_number")
                                      .arg(LocaleFormat.localizeDigits(updateController.versionNumber))
                                alignToUi: true
                                color: Theme.accent
                                font.pixelSize: Theme.typeMetaSize
                                font.weight: Theme.weightDemiBold
                            }
                            DirectionAwareLabel {
                                text: root.releaseChannelLabel(updateController.releaseChannel,
                                                               updateController.releaseChannelNumber)
                                alignToUi: true
                                color: Theme.inkMuted
                                font.pixelSize: Theme.typeMetaSize
                            }
                            Item { Layout.fillWidth: true }
                        }
                        DirectionAwareLabel {
                            Layout.fillWidth: true
                            visible: updateController.releaseChannel !== "stable"
                            text: qsTrId("genycaster.update.prerelease_info")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.WordWrap
                        }
                    }

                    DirectionAwareLabel {
                        Layout.columnSpan: root.contentColumns
                        objectName: "wasmUpdateDescription"
                        visible: root.webAssembly
                        Layout.fillWidth: true
                        text: qsTrId("genycaster.settings.wasm_update_description")
                        color: Theme.inkMuted
                        font.pixelSize: Theme.typeLabelSize
                        wrapMode: Text.WordWrap
                    }

                    ReadToggleCard {
                        Layout.columnSpan: root.contentColumns
                        visible: !root.webAssembly
                        titleText: qsTrId("genycaster.settings.check_for_updates_automatically")
                        descriptionText: qsTrId("genycaster.settings.look_for_published_genycaster_releases_once_per_day_no")
                        iconGlyph: Theme.iconRefresh
                        checked: updateController.autoCheckEnabled
                        onCheckedRequested: checked => updateController.setAutoCheckEnabled(checked)
                    }

                    Superellipse {
                        Layout.alignment: Qt.AlignTop
                        objectName: "wasmUpdatePanel"
                        visible: root.webAssembly
                        Layout.fillWidth: true
                        implicitHeight: webUpdaterColumn.implicitHeight + Theme.space4 * 2
                        fillColor: Theme.surfaceMuted
                        borderWidth: Theme.strokeHairline
                        borderColor: Theme.borderSubtle
                        curveDepth: Theme.curveContainer

                        ColumnLayout {
                            id: webUpdaterColumn
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.space4
                            spacing: Theme.space3

                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                text: updateController.webRefreshing
                                      ? qsTrId("genycaster.settings.wasm_updating")
                                      : qsTrId("genycaster.settings.wasm_refresh_hint")
                                font.pixelSize: Theme.typeBodySize
                                color: Theme.ink
                                wrapMode: Text.WordWrap
                            }
                            SettingsAction {
                                quiet: true
                                enabled: !updateController.checking && !updateController.webRefreshing
                                text: updateController.checking
                                      ? qsTrId("genycaster.settings.checking")
                                      : qsTrId("genycaster.settings.check_now")
                                onClicked: updateController.checkForUpdates()
                            }
                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                visible: updateController.updateAvailable
                                text: updateController.latestVersion === updateController.appVersion
                                      ? qsTrId("genycaster.update.build_label").arg(
                                            LocaleFormat.localizeDigits(updateController.webCurrentBuild))
                                        + (Theme.rtl ? "  ←  " : "  →  ")
                                        + qsTrId("genycaster.update.build_label").arg(
                                            LocaleFormat.localizeDigits(updateController.webLatestBuild))
                                      : qsTrId("genycaster.update.current") + ": "
                                        + LocaleFormat.localizeDigits(updateController.appVersion)
                                        + (Theme.rtl ? "  ←  " : "  →  ")
                                        + qsTrId("genycaster.update.new") + ": "
                                        + LocaleFormat.localizeDigits(updateController.latestVersion)
                                alignToUi: true
                                color: Theme.inkMuted
                                font.pixelSize: Theme.typeCaptionSize
                                wrapMode: Text.Wrap
                            }
                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                visible: updateController.webUpdateChecked
                                         && !updateController.updateAvailable && !updateController.checking
                                text: qsTrId("genycaster.update.up_to_date")
                                color: Theme.inkMuted
                                font.pixelSize: Theme.typeCaptionSize
                                wrapMode: Text.Wrap
                            }
                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                visible: updateController.releaseType.length > 0
                                text: root.releaseTypeLabel(updateController.releaseType)
                                      + (updateController.releaseTitle.length > 0
                                         ? " · " + updateController.releaseTitle : "")
                                color: Theme.accent
                                font.pixelSize: Theme.typeCaptionSize
                                wrapMode: Text.Wrap
                            }
                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                visible: updateController.releaseSummary.length > 0
                                text: LocaleFormat.localizeDigits(updateController.releaseSummary)
                                color: Theme.inkMuted
                                font.pixelSize: Theme.typeCaptionSize
                                wrapMode: Text.Wrap
                            }
                            ReadableMarkdown {
                                Layout.fillWidth: true
                                visible: updateController.releaseNotes.length > 0
                                markdownSource: LocaleFormat.localizeDigits(
                                    updateController.releaseNotes)
                                font.pixelSize: Theme.typeLabelSize
                                lineHeight: 1.5
                            }
                            DirectionAwareLabel {
                                visible: updateController.error.length > 0
                                Layout.fillWidth: true
                                text: updateController.error
                                color: Theme.warning
                                font.pixelSize: Theme.typeCaptionSize
                                wrapMode: Text.WordWrap
                            }
                            SettingsAction {
                                objectName: "wasmRefreshUpdateButton"
                                prominent: true
                                iconGlyph: Theme.iconRefresh
                                enabled: !updateController.webRefreshing
                                text: updateController.webRefreshing
                                      ? qsTrId("genycaster.settings.wasm_updating")
                                      : qsTrId("genycaster.settings.wasm_refresh_now")
                                onClicked: updateController.refreshWebApp()
                            }
                            GenySpinner {
                                visible: updateController.webRefreshing
                                running: visible
                                Layout.alignment: Qt.AlignHCenter
                            }
                        }
                    }

                    Superellipse {
                        Layout.alignment: Qt.AlignTop
                        visible: !root.webAssembly
                        Layout.fillWidth: true
                        implicitHeight: updaterColumn.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        borderWidth: Theme.strokeHairline
                        borderColor: Theme.borderSubtle
                        curveDepth: Theme.curveContainer

                        ColumnLayout {
                            id: updaterColumn
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.space3
                            spacing: Theme.space2

                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                text: updateController.status
                                color: updateController.error.length > 0 ? Theme.warning : Theme.ink
                                font.pixelSize: Theme.typeMetaSize
                                wrapMode: Text.WordWrap
                            }

                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                visible: updateController.latestVersion.length > 0
                                text: qsTrId("genycaster.settings.latest_release_1")
                                      .arg(LocaleFormat.localizeDigits(updateController.latestVersion))
                                color: Theme.inkMuted
                                font.pixelSize: Theme.typeCaptionSize
                            }

                            DirectionAwareLabel {
                                Layout.fillWidth: true
                                visible: updateController.error.length > 0
                                text: updateController.error
                                color: Theme.warning
                                font.pixelSize: Theme.typeCaptionSize
                                wrapMode: Text.WordWrap
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                layoutDirection: Theme.uiDirection
                                spacing: Theme.space2
                                GenySpinner {
                                    visible: updateController.checking || updateController.downloading
                                    running: visible
                                }
                                DirectionAwareLabel {
                                    visible: updateController.downloading
                                    Layout.fillWidth: true
                                    text: qsTrId("genycaster.settings.download_1")
                                      .arg(LocaleFormat.formatInteger(Math.round(updateController.downloadProgress * 100)))
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeCaptionSize
                                }
                                Item { Layout.fillWidth: true }
                            }

                            GenyProgressBar {
                                Layout.fillWidth: true
                                compact: true
                                visible: updateController.downloading
                                from: 0
                                to: 1
                                value: updateController.downloadProgress
                                indeterminate: updateController.downloadProgress <= 0
                            }
                            SettingsAction {
                                text: updateController.checking ? qsTrId("genycaster.settings.checking") : qsTrId("genycaster.settings.check_now")
                                enabled: !updateController.checking && !updateController.downloading
                                onClicked: updateController.checkForUpdates()
                            }
                            SettingsAction {
                                visible: updateController.downloadSupported && updateController.canDownload
                                enabled: !updateController.checking && !updateController.downloading
                                prominent: true
                                text: updateController.downloadedFilePath.length > 0
                                      ? qsTrId("genycaster.settings.open_verified_installer")
                                      : qsTrId("genycaster.settings.download_verified_update")
                                onClicked: {
                                    if (updateController.downloadedFilePath.length > 0)
                                        updateController.openDownloadedUpdate()
                                    else
                                        updateController.downloadUpdate()
                                }
                            }
                        }
                    }

                    // Voluntary community action: open the official repository,
                    // never claim the user already starred it or invent counts.
                    Superellipse {
                        Layout.alignment: Qt.AlignTop
                        objectName: "genycasterGithubStarCard"
                        Layout.fillWidth: true
                        implicitHeight: githubStarContent.implicitHeight + Theme.space3 * 2
                        fillColor: Theme.surfaceMuted
                        borderColor: Theme.borderMuted
                        borderWidth: Theme.strokeHairline
                        curveDepth: Theme.curveContainer

                        ColumnLayout {
                            id: githubStarContent
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.space3
                            spacing: Theme.space2

                            RowLayout {
                                Layout.fillWidth: true
                                layoutDirection: Theme.uiDirection
                                spacing: Theme.space3
                                Superellipse {
                                    Layout.preferredWidth: 40
                                    Layout.preferredHeight: 40
                                    fillColor: Theme.primarySurface
                                    borderWidth: Theme.strokeHairline
                                    borderColor: Theme.borderMuted
                                    curveDepth: Theme.curveControl
                                    Icon {
                                        anchors.centerIn: parent
                                        text: Theme.iconPriorityStar
                                        preferredSize: 21
                                        color: Theme.accent
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: Theme.space1
                                    DirectionAwareLabel {
                                        Layout.fillWidth: true
                                        text: qsTrId("genycaster.settings.github_star_title")
                                        color: Theme.ink
                                        font.pixelSize: Theme.typeLabelSize
                                        font.weight: Theme.weightDemiBold
                                        wrapMode: Text.WordWrap
                                    }
                                    DirectionAwareLabel {
                                        Layout.fillWidth: true
                                        text: qsTrId("genycaster.settings.github_star_description")
                                        color: Theme.inkMuted
                                        font.pixelSize: Theme.typeCaptionSize
                                        wrapMode: Text.WordWrap
                                    }
                                }
                            }
                            SettingsAction {
                                objectName: "genycasterStarOnGithub"
                                iconGlyph: Theme.iconPriorityStar
                                text: qsTrId("genycaster.settings.github_star_action")
                                onClicked: Qt.openUrlExternally("https://github.com/genyleap/genycaster")
                            }
                        }
                    }
                }
            }
                }
            }

            Loader {
                id: recoveryPage
                active: (!root.mobilePresentation || !root.mobileIndexOpen) && root.currentSection === 5
                asynchronous: false
                sourceComponent: Component {
            ScrollView {
                id: recoverySettingsScroll
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                ScrollBar.vertical: GenyScrollBar {}

                PreferenceGrid {
                    width: recoverySettingsScroll.availableWidth

                    DirectionAwareLabel {
                        Layout.columnSpan: root.contentColumns
                        Layout.fillWidth: true
                        text: qsTrId("genycaster.setup.recovery_title")
                        color: Theme.ink
                        font.pixelSize: Theme.typeTitle2Size
                        font.weight: Theme.weightBold
                    }
                    RecoveryPanel {
                        DirectionAwareLabel {
                            visible: !presentationBridge.writeReady
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.setup.recovery_privacy")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeLabelSize
                            wrapMode: Text.WordWrap
                        }
                        DirectionAwareLabel {
                            visible: presentationBridge.signerErrorText.length > 0
                            Layout.fillWidth: true
                            text: presentationBridge.signerErrorText
                            color: Theme.warning
                            wrapMode: Text.WordWrap
                        }
                        SettingsAction {
                            objectName: "settingsRecoveryImport"
                            prominent: true
                            enabled: presentationBridge.isAuthenticated
                                     && !presentationBridge.signerBusy
                            visible: presentationBridge.isAuthenticated && !presentationBridge.writeReady
                            text: qsTrId("genycaster.shell.enable_publishing_with_recovery_phrase")
                            onClicked: {
                                root.close()
                                root.recoverySignerRequested()
                            }
                        }
                        DirectionAwareLabel {
                            visible: presentationBridge.isAuthenticated && presentationBridge.writeReady
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.setup.recovery_signer_ready")
                            color: Theme.positive
                            font.pixelSize: Theme.typeLabelSize
                            wrapMode: Text.WordWrap
                        }
                        SettingsAction {
                            objectName: "settingsRecoveryExplanation"
                            visible: presentationBridge.isAuthenticated
                            quiet: true
                            elevated: false
                            iconGlyph: Theme.iconInfo
                            text: qsTrId("genycaster.setup.recovery_why_no_words")
                            onClicked: root.showRecoveryExplanation = !root.showRecoveryExplanation
                        }
                        DirectionAwareLabel {
                            visible: root.showRecoveryExplanation
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.setup.recovery_phrase_unavailable")
                            color: Theme.inkMuted
                            font.pixelSize: Theme.typeCaptionSize
                            wrapMode: Text.WordWrap
                        }
                    }

                    RecoveryPanel {
                        visible: presentationBridge.isAuthenticated
                        DirectionAwareLabel {
                            visible: !root.mobilePresentation
                            Layout.fillWidth: true
                            text: qsTrId("genycaster.settings.mobile_account_security")
                            color: Theme.ink
                            font.pixelSize: Theme.typeLabelSize
                            font.weight: Theme.weightDemiBold
                            wrapMode: Text.WordWrap
                        }
                        SettingsAction {
                            objectName: "settingsRecoveryRevoke"
                            visible: presentationBridge.isAuthenticated
                            destructive: true
                            text: qsTrId("genycaster.shell.revoke_signer")
                            enabled: presentationBridge.writeReady && !presentationBridge.signerBusy
                            onClicked: presentationBridge.revokeSigner()
                        }
                        SettingsAction {
                            objectName: "settingsRecoverySignOut"
                            visible: presentationBridge.isAuthenticated
                            text: qsTrId("genycaster.shell.sign_out")
                            onClicked: {
                                root.close()
                                root.signOutConfirmationRequested()
                            }
                        }
                    }
                }
            }
                }
            }
            Loader {
                id: nodePage
                active: (!root.mobilePresentation || !root.mobileIndexOpen) && root.currentSection === 6
                asynchronous: false
                sourceComponent: Component {
            ScrollView {
                id: nodeSettingsScroll
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                ScrollBar.vertical: GenyScrollBar {}

                NodeManagementPanel {
                    width: nodeSettingsScroll.availableWidth
                    showPageTitle: !root.mobilePresentation
                }
            }
                }
            }
            Loader {
                id: notificationSettingsPage
                active: (!root.mobilePresentation || !root.mobileIndexOpen) && root.currentSection === 7
                asynchronous: false
                sourceComponent: Component {
                    ScrollView {
                        id: notificationSettingsScroll
                        clip: true
                        contentWidth: availableWidth
                        ScrollBar.horizontal: GenyScrollBar { policy: ScrollBar.AlwaysOff }
                        ScrollBar.vertical: GenyScrollBar {}
                        Item {
                            width: notificationSettingsScroll.availableWidth
                            implicitHeight: notificationPrefsContent.implicitHeight
                            ColumnLayout {
                                id: notificationPrefsContent
                                anchors.top: parent.top
                                width: parent.width
                                spacing: Theme.space3
                                readonly property var prefs: openProofConnections.pushPreferences || ({})
                                readonly property bool signedIn: presentationBridge.isAuthenticated
                                readonly property bool activePush: prefs.enabled === true
                                readonly property bool editable: signedIn && activePush && prefs.busy !== true
                                DirectionAwareLabel {
                                    Layout.fillWidth: true
                                    visible: !root.mobilePresentation
                                    text: qsTrId("genycaster.settings.notifications")
                                    color: Theme.ink
                                    font.pixelSize: Theme.typeTitle2Size
                                    font.weight: Theme.weightBold
                                }
                                GridLayout {
                                    id: notificationSettingsGrid
                                    Layout.fillWidth: true
                                    columns: !root.mobilePresentation && width >= Theme.scaleUi(740) * Math.max(1, Theme.fontScale) ? 2 : 1
                                    layoutDirection: Theme.uiDirection
                                    columnSpacing: Theme.space4
                                    rowSpacing: Theme.space4
                                    uniformCellWidths: columns === 2

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        Layout.preferredWidth: 1
                                        Layout.alignment: Qt.AlignTop
                                        spacing: Theme.space3
                                        NotificationSettingsHeading {
                                            objectName: "notificationDeliveryHeading"
                                            text: qsTrId("genycaster.settings.push_delivery")
                                        }
                                        NotificationSettingsGroup {
                                            objectName: "notificationDeliveryGroup"
                                            NotificationSettingsSwitch {
                                                objectName: "settingsPushToggle"
                                                text: qsTrId("genycaster.notifications.push_title")
                                                description: qsTrId("genycaster.settings.push_description")
                                                selected: notificationPrefsContent.prefs.desiredEnabled === true
                                                enabled: notificationPrefsContent.signedIn && (selected || notificationPrefsContent.prefs.busy !== true)
                                                onChangeRequested: value => openProofConnections.setPushEnabled(value)
                                            }
                                            RowLayout {
                                                Layout.fillWidth: true
                                                Layout.leftMargin: Theme.space2
                                                Layout.rightMargin: Theme.space2
                                                Layout.bottomMargin: Theme.space2
                                                spacing: Theme.space2
                                                layoutDirection: Theme.uiDirection
                                                Rectangle {
                                                    width: Theme.scaleUi(7)
                                                    height: width
                                                    radius: width / 2
                                                    color: notificationPrefsContent.activePush ? Theme.positive : Theme.inkMuted
                                                }
                                                DirectionAwareLabel {
                                                    Layout.fillWidth: true
                                                    text: !notificationPrefsContent.signedIn ? qsTrId("genycaster.notifications.sign_in_required")
                                                        : notificationPrefsContent.prefs.desiredEnabled !== true ? qsTrId("genycaster.settings.push_off")
                                                        : notificationPrefsContent.prefs.error ? qsTrId("genycaster.notifications.push_unavailable")
                                                        : notificationPrefsContent.activePush ? qsTrId("genycaster.settings.push_active")
                                                        : notificationPrefsContent.prefs.busy === true ? qsTrId("genycaster.settings.push_connecting")
                                                        : notificationPrefsContent.prefs.permission === "denied" ? qsTrId("genycaster.notifications.push_denied")
                                                        : notificationPrefsContent.prefs.available !== true || notificationPrefsContent.prefs.error ? qsTrId("genycaster.notifications.push_unavailable")
                                                        : qsTrId("genycaster.settings.push_permission_needed")
                                                    color: Theme.inkMuted
                                                    font.pixelSize: Theme.typeMetaSize
                                                    wrapMode: Text.Wrap
                                                }
                                                ActionButton {
                                                    visible: notificationPrefsContent.signedIn && notificationPrefsContent.prefs.desiredEnabled === true
                                                        && !notificationPrefsContent.activePush && notificationPrefsContent.prefs.busy !== true
                                                        && notificationPrefsContent.prefs.permission !== "denied"
                                                    compact: true
                                                    quiet: true
                                                    text: notificationPrefsContent.prefs.available === true
                                                        ? qsTrId("genycaster.notifications.desktop_enable") : qsTrId("genycaster.profile.refresh")
                                                    onClicked: {
                                                        if (notificationPrefsContent.prefs.available === true) openProofConnections.setPushEnabled(true)
                                                        else openProofConnections.retryPushPreferences()
                                                    }
                                                }
                                            }
                                            NotificationSettingsDivider { visible: presentationBridge.desktopNotificationAvailable }
                                            NotificationSettingsSwitch {
                                                objectName: "settingsDesktopAlertsToggle"
                                                visible: presentationBridge.desktopNotificationAvailable
                                                enabled: notificationPrefsContent.signedIn
                                                text: qsTrId("genycaster.settings.local_alerts")
                                                description: qsTrId("genycaster.notifications.desktop_running_only")
                                                selected: presentationBridge.desktopNotificationEnabled
                                                onChangeRequested: value => presentationBridge.setDesktopNotificationEnabled(value)
                                            }
                                        }
                                        NotificationSettingsHeading {
                                            objectName: "notificationSourcesHeading"
                                            text: qsTrId("genycaster.settings.push_sources")
                                        }
                                        GridLayout {
                                            Layout.fillWidth: true
                                            columns: width >= Theme.scaleUi(420) * Math.max(1, Theme.fontScale) ? 3 : 1
                                            uniformCellWidths: columns > 1
                                            uniformCellHeights: columns > 1
                                            rowSpacing: Theme.space2
                                            columnSpacing: Theme.space2
                                            layoutDirection: Theme.uiDirection
                                            Repeater {
                                                model: [
                                                    {key:"all",label:qsTrId("genycaster.stats.all"),glyph:Theme.iconGlobe},
                                                    {key:"farcaster",label:"Farcaster",glyph:"brands/farcaster"},
                                                    {key:"hypersnap",label:"HyperSnap",glyph:"quilibrium/hypersnap"}
                                                ]
                                                delegate: RadioButton {
                                                    id: sourceChoice
                                                    required property var modelData
                                                    readonly property bool sourceConfigured: modelData.key === "all"
                                                        ? (notificationPrefsContent.prefs.sources || []).length > 0
                                                        : (notificationPrefsContent.prefs.sources || []).indexOf(modelData.key) >= 0
                                                    Layout.fillWidth: true
                                                    Layout.fillHeight: true
                                                    Layout.minimumWidth: 0
                                                    text: modelData.label
                                                    autoExclusive: false
                                                    hoverEnabled: true
                                                    indicator: null
                                                    padding: Theme.space2
                                                    checked: (notificationPrefsContent.prefs.source || "all") === modelData.key
                                                    enabled: notificationPrefsContent.editable && sourceConfigured
                                                    Accessible.name: text
                                                    Accessible.description: sourceConfigured ? "" : qsTrId("genycaster.settings.push_source_unconfigured")
                                                    contentItem: ColumnLayout {
                                                        spacing: Theme.space2
                                                        Superellipse {
                                                            Layout.fillWidth: true
                                                            Layout.preferredHeight: Theme.scaleUi(58)
                                                            fillColor: Theme.background
                                                            borderWidth: Theme.strokeHairline
                                                            borderColor: Theme.borderMuted
                                                            curveDepth: Theme.curveControl
                                                            Row {
                                                                anchors.centerIn: parent
                                                                spacing: Theme.space2
                                                                Repeater {
                                                                    model: sourceChoice.modelData.key === "all"
                                                                        ? ((notificationPrefsContent.prefs.sources || []).length > 0
                                                                            ? (notificationPrefsContent.prefs.sources || []).map(source => source === "farcaster" ? "brands/farcaster" : "quilibrium/hypersnap")
                                                                            : [Theme.iconGlobe]) : [sourceChoice.modelData.glyph]
                                                                    delegate: Superellipse {
                                                                        required property string modelData
                                                                        width: Theme.scaleUi(32)
                                                                        height: width
                                                                        fillColor: sourceChoice.checked ? Theme.primarySurface : Theme.surfaceRaised
                                                                        borderWidth: 0
                                                                        curveDepth: Theme.curveCompact
                                                                        Icon {
                                                                            anchors.centerIn: parent
                                                                            text: modelData
                                                                            color: !sourceChoice.sourceConfigured ? Theme.inkDisabled
                                                                                : sourceChoice.checked ? Theme.accent : Theme.ink
                                                                            preferredSize: Theme.iconSizeSmall
                                                                        }
                                                                    }
                                                                }
                                                            }
                                                        }
                                                        RowLayout {
                                                            Layout.fillWidth: true
                                                            layoutDirection: Theme.uiDirection
                                                            spacing: Theme.space1
                                                            DirectionAwareLabel {
                                                                Layout.fillWidth: true
                                                                text: sourceChoice.text
                                                                color: !sourceChoice.sourceConfigured ? Theme.inkMuted
                                                                    : sourceChoice.checked ? Theme.accent : Theme.ink
                                                                font.pixelSize: Theme.typeLabelSize
                                                                font.weight: Theme.weightDemiBold
                                                                wrapMode: Text.Wrap
                                                            }
                                                            GenyRadioIndicator { checked: sourceChoice.checked }
                                                        }
                                                        DirectionAwareLabel {
                                                            Layout.fillWidth: true
                                                            visible: !sourceChoice.sourceConfigured && notificationPrefsContent.activePush
                                                            text: qsTrId("genycaster.settings.push_source_unconfigured")
                                                            color: Theme.inkMuted
                                                            font.pixelSize: Theme.typeCaptionSize
                                                            wrapMode: Text.Wrap
                                                        }
                                                    }
                                                    background: Superellipse {
                                                        fillColor: sourceChoice.checked ? Theme.primarySurface
                                                            : sourceChoice.hovered && sourceChoice.enabled ? Theme.castHover : Theme.surfaceMuted
                                                        borderWidth: sourceChoice.checked || Theme.keyboardFocusVisible(sourceChoice) ? Theme.strokeEmphasis : Theme.strokeHairline
                                                        borderColor: Theme.keyboardFocusVisible(sourceChoice) ? Theme.focus
                                                            : sourceChoice.checked ? Theme.accent : Theme.borderSubtle
                                                        curveDepth: Theme.curveContainer
                                                        elevation: sourceChoice.checked ? Theme.elevationControl : Theme.elevationNone
                                                        Behavior on fillColor { ColorAnimation { duration: Theme.motionFast } }
                                                        Behavior on borderColor { ColorAnimation { duration: Theme.motionFast } }
                                                    }
                                                    onClicked: {
                                                        openProofConnections.setPushSource(modelData.key)
                                                        checked = Qt.binding(() => (notificationPrefsContent.prefs.source || "all") === modelData.key)
                                                    }
                                                }
                                            }
                                        }
                                        DirectionAwareLabel {
                                            Layout.fillWidth: true
                                            text: qsTrId("genycaster.settings.push_sources_hint")
                                            color: Theme.inkMuted
                                            font.pixelSize: Theme.typeCaptionSize
                                            wrapMode: Text.Wrap
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        Layout.preferredWidth: 1
                                        Layout.alignment: Qt.AlignTop
                                        spacing: Theme.space3
                                        NotificationSettingsHeading {
                                            objectName: "notificationCategoriesHeading"
                                            text: qsTrId("genycaster.notifications.push_categories")
                                        }
                                        NotificationSettingsGroup {
                                            objectName: "notificationCategoriesGroup"
                                            Repeater {
                                                model: [
                                                    {key:"reply",label:qsTrId("genycaster.stats.replies")},
                                                    {key:"mention",label:qsTrId("genycaster.notifications.filter_mentions")},
                                                    {key:"reaction",label:qsTrId("genycaster.stats.likes")},
                                                    {key:"recast",label:qsTrId("genycaster.stats.recasts")},
                                                    {key:"follow",label:qsTrId("genycaster.stats.followers")},
                                                    {key:"quote",label:qsTrId("genycaster.composer.quote")},
                                                    {key:"buzz",label:"GenyBuzz"}
                                                ]
                                                delegate: ColumnLayout {
                                                    required property var modelData
                                                    required property int index
                                                    Layout.fillWidth: true
                                                    spacing: 0
                                                    NotificationSettingsDivider { visible: index > 0 }
                                                    NotificationSettingsSwitch {
                                                        text: modelData.label
                                                        selected: (notificationPrefsContent.prefs.kinds || []).indexOf(modelData.key) >= 0
                                                        enabled: notificationPrefsContent.editable && (!selected || (notificationPrefsContent.prefs.kinds || []).length > 1)
                                                        onChangeRequested: value => {
                                                            const next = Array.from(notificationPrefsContent.prefs.kinds || [])
                                                            const i = next.indexOf(modelData.key)
                                                            if (!value && i >= 0) next.splice(i, 1)
                                                            else if (value && i < 0) next.push(modelData.key)
                                                            openProofConnections.setPushKinds(next)
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        }

        Superellipse {
            visible: root.currentSection === 3
            Layout.fillWidth: true
            implicitHeight: readApiNoteRow.implicitHeight + Theme.space2 * 2
            fillColor: Theme.surfaceMuted
            borderWidth: Theme.strokeHairline
            borderColor: Theme.borderMuted
            curveDepth: Theme.curveCompact

            RowLayout {
                id: readApiNoteRow
                anchors.fill: parent
                anchors.margins: Theme.space2
                spacing: Theme.space2
                layoutDirection: Theme.uiDirection

                Superellipse {
                    Layout.preferredWidth: 28
                    Layout.preferredHeight: 28
                    fillColor: Theme.primarySurface
                    curveDepth: Theme.curveTiny
                    Icon {
                        anchors.centerIn: parent
                        text: Theme.iconInfo
                        color: Theme.accent
                        preferredSize: Theme.typeCaptionSize
                    }
                }

                DirectionAwareLabel {
                    Layout.fillWidth: true
                    text: qsTrId("genycaster.settings.read_api_note")
                    color: Theme.inkMuted
                    font.pixelSize: Theme.typeCaptionSize
                    lineHeight: Theme.typeCaptionLineHeight
                    wrapMode: Text.Wrap
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: Theme.divider
        }

        RowLayout {
            Layout.fillWidth: true
            layoutDirection: Theme.uiDirection
            spacing: Theme.space2
            ActionButton {
                compact: true
                quiet: true
                text: qsTrId("genycaster.settings.reset_all")
                onClicked: {
                    appearanceController.resetAppearance()
                    localizationController.resetToSystemDefaults()
                    liveInsights.setMarketPriceDecimals(8)
                    presentationBridge.setFeedPageSize(20)
                    presentationBridge.setContextHydrationLimit(40)
                    presentationBridge.setLinkPreviewPrefetchEnabled(true)
                    presentationBridge.setInlineYouTubeEnabled(true)
                    presentationBridge.setBufferNewPosts(true)
                }
            }
            Item { Layout.fillWidth: true }
            ActionButton {
                prominent: true
                text: qsTrId("genycaster.locale.done")
                onClicked: root.close()
            }
        }
    }
    ProUpgradeNotice {
        id: marketProNotice
        featureLabel: qsTrId("genycaster.pro.market_pulse")
        onUpgradeRequested: root.proDetailsRequested()
    }
}
