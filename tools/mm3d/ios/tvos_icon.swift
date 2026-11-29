import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

let args = CommandLine.arguments
guard args.count == 6, let width = Int(args[3]), let height = Int(args[4]),
      let canvas = CGContext(data: nil, width: width, height: height,
                             bitsPerComponent: 8, bytesPerRow: 0,
                             space: CGColorSpace(name: CGColorSpace.sRGB)!,
                             bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
else { fatalError("Expected source, output, width, height and layer") }

let bounds = CGRect(x: 0, y: 0, width: width, height: height)
if args[5] != "front" {
    let colors = [CGColor(red: 0.20, green: 0.105, blue: 0.32, alpha: 1),
                  CGColor(red: 0.025, green: 0.015, blue: 0.04, alpha: 1)]
    let gradient = CGGradient(colorsSpace: canvas.colorSpace, colors: colors as CFArray, locations: nil)!
    canvas.drawLinearGradient(gradient, start: CGPoint(x: 0, y: height),
                              end: .zero, options: [])
}
if args[5] != "back" {
    guard let source = CGImageSourceCreateWithURL(URL(fileURLWithPath: args[1]) as CFURL, nil),
          let image = CGImageSourceCreateImageAtIndex(source, 0, nil),
          let icon = image.cropping(to: CGRect(x: 72, y: 72, width: 288, height: 288))
    else { fatalError("Cannot open the approved icon foreground") }
    // Use the original transparent artwork at the same size as in the iOS icon.
    // The entire TV gradient belongs to the background layer.
    let scale = min(bounds.width / CGFloat(icon.width), bounds.height / CGFloat(icon.height)) * 0.716
    let size = CGSize(width: CGFloat(icon.width) * scale, height: CGFloat(icon.height) * scale)
    canvas.interpolationQuality = .high
    canvas.draw(icon, in: CGRect(x: bounds.midX - size.width / 2, y: bounds.midY - size.height / 2,
                                width: size.width, height: size.height))
}
let url = URL(fileURLWithPath: args[2])
guard let destination = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil)
else { fatalError("Cannot write the icon layer") }
CGImageDestinationAddImage(destination, canvas.makeImage()!, nil)
guard CGImageDestinationFinalize(destination) else { fatalError("Cannot finalize the icon layer") }
