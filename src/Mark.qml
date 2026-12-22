import QtQuick
import QtQuick.Shapes

// The mark of the app: one beat on a level line. The window draws this
// file, and the app icon (pkgbuild/healthbank.svg) repeats its line.
Item {
    id: mark

    property real size: 24
    property color color: "white"

    width: size
    height: size

    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: mark.color
            strokeWidth: Math.max(1.5, mark.size * 0.08)
            fillColor: "transparent"
            capStyle: ShapePath.FlatCap
            joinStyle: ShapePath.MiterJoin

            startX: mark.size * 0.10; startY: mark.size * 0.55
            PathLine { x: mark.size * 0.34; y: mark.size * 0.55 }
            PathLine { x: mark.size * 0.44; y: mark.size * 0.24 }
            PathLine { x: mark.size * 0.58; y: mark.size * 0.80 }
            PathLine { x: mark.size * 0.67; y: mark.size * 0.55 }
            PathLine { x: mark.size * 0.90; y: mark.size * 0.55 }
        }
    }
}
