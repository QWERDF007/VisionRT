import QtQuick
import QtQuick.Controls
import quickui
import VisionRT.Ui 1.0

WorkbenchMenu {
    id: root
    property bool showNoneOption: false
    property string noneText: "无"
    property string searchPlaceholder: "搜索工具或端口..."
    property real minMenuWidth: 180
    property bool itemEnabled: true
    // Unified group shape: [{ node: string, title: string, items: [{ port, label, ... }] }]
    property var groups: []
    property string search: ""
    property bool noneItemVisible: false

    signal noneTriggered
    signal itemTriggered(var group, var item)

    readonly property bool noneMatchesSearch: {
        const q = root.search.trim().toLowerCase();
        return q.length === 0 || root.noneText.toLowerCase().indexOf(q) >= 0;
    }

    readonly property var filteredGroups: {
        const source = root.groups || [];
        const q = root.search.trim().toLowerCase();
        if (q.length === 0)
            return source;
        let result = [];
        for (let group of source) {
            const titleMatch = (group.title || "").toLowerCase().indexOf(q) >= 0;
            let matchedItems = [];
            for (let item of (group.items || [])) {
                const labelText = (item.label || "").toLowerCase();
                const portText = item.port !== undefined ? String(item.port) : "";
                if (titleMatch || labelText.indexOf(q) >= 0 || portText.indexOf(q) >= 0)
                    matchedItems.push(item);
            }
            if (matchedItems.length > 0) {
                result.push({
                    node: group.node,
                    title: group.title,
                    items: matchedItems
                });
            }
        }
        return result;
    }

    onAboutToShow: search = ""
    onClosed: search = ""

    Item {
        implicitWidth: Math.max(180, root.minMenuWidth)
        implicitHeight: VisionRTSize.ContentSize
        WorkbenchTextField {
            id: searchField
            objectName: "bindingMenuSearch"
            anchors.fill: parent
            anchors.margins: 5
            placeholderText: root.searchPlaceholder
            text: root.search
            onTextChanged: root.search = text
        }
    }

    Instantiator {
        id: noneInstantiator
        active: root.showNoneOption && root.noneMatchesSearch
        delegate: QuiMenuItem {
            text: root.noneText
            checkable: false
            enabled: root.itemEnabled
            onTriggered: {
                root.noneTriggered();
                root.close();
            }
        }
        onObjectAdded: function (index, object) {
            root.insertItem(1, object);
            root.noneItemVisible = true;
        }
        onObjectRemoved: function (index, object) {
            root.removeItem(object);
            root.noneItemVisible = false;
        }
    }

    Instantiator {
        id: groupInstantiator
        model: root.filteredGroups
        delegate: WorkbenchMenu {
            id: toolSubMenu
            required property var modelData
            property string targetNode: modelData.node
            title: modelData.title
            Instantiator {
                model: toolSubMenu.modelData.items
                delegate: QuiMenuItem {
                    required property var modelData
                    text: modelData.label
                    checkable: false
                    enabled: root.itemEnabled
                    onTriggered: {
                        root.itemTriggered(toolSubMenu.modelData, modelData);
                        root.close();
                    }
                }
                onObjectAdded: function (index, object) {
                    toolSubMenu.insertItem(index, object);
                }
                onObjectRemoved: function (index, object) {
                    toolSubMenu.removeItem(object);
                }
            }
        }
        onObjectAdded: function (index, object) {
            root.insertMenu(index + 1 + (root.noneItemVisible ? 1 : 0), object);
        }
        onObjectRemoved: function (index, object) {
            root.removeMenu(object);
        }
    }
}
