# kvmux: brand assets (Console, concept E)

This package contains final vector masters, raster app icons, tray/menu bar states and installer/web/GitHub artwork. The monitor with negative-space pointer is the original Stage 1 Console design. The brand is always written **kvmux**.

## Style note
- Brand orange: **#f36926** (243, 105, 38).
- Dark neutral: **#121820** (18, 24, 32). White: **#ffffff**. Pure black: **#000000**.
- Orange vs dark ≈ 5.83:1; orange vs white ≈ 3.06:1. Use dark neutral wordmark on white, white wordmark on dark. Never use orange wordmark on a light background.
- Type: Space Grotesk Bold (SIL OFL 1.1), with the exact Stage 1 optical letter spacing. Packaging supporting text uses Space Grotesk Regular. All vector wordmarks are outlined: no live fonts, linked images or raster content.
- Master symbol uses a 64-unit square with geometric artwork spanning x=4–60, y=8–60. Keep at least 8 units (1/8 of symbol canvas height) clear around the artwork, beyond the intrinsic transparent padding. Keep the built-in gap between symbol and wordmark.
- Minimum: symbol artboard 16 px with the tuned PNG or SVG; lockup and standalone wordmark artboard height 24 px (approx. 95px and 67px wide respectively). For tiny UI use only the symbol. The template/tray state variants are tested at 16px; use @2x at high DPR.
- Colour SVGs have transparent backgrounds except explicit GitHub README plates. The pointer is transparent negative space rather than black ink.
- Native Windows 16, 20, 24 and 32 drawings have separately tuned body bounds, corner radii, pedestal and cut-out pointer, not a resized 256 px image. Source grid SVGs are under masters/pixel-grid/. Other small raster variants reuse matching geometry where applicable.
- Connected tray state = solid round badge. Agent-control state = ring badge. A transparent clearance notch separates both badges from the monitor. Black and white sets have uniform RGB colour and variable alpha. Render as template on macOS; on other platforms choose the matching theme. No orange status state.

## Folder tree / integration
```
kvmux-brand-assets/
  masters/                 original plain SVG art, plus grid-tuned sources
    pixel-grid/
  windows/                 kvmux.ico, original rendered PNG frames
    frames/
  macos/                   1024 SVG/PNG master, kvmux.icns and kvmux.iconset/
    kvmux.iconset/
  linux/hicolor/           install under <icon-theme-root>/hicolor/
    <size>x<size>/apps/
    scalable/apps/
  in-app/                  PNG only, grouped by 1x / 2x
  tray/                    template PNGs, black / white, three states, 1x / 2x
  installer/
    windows/               Inno Setup side and header, 1x / 2x
    macos/                 DMG background, 1x / 2x
  web/                     favicon SVG/ICO, touch icon, 192 and 512 PNGs
  github/                  avatar, social preview, README headers
  README.md                style and setup notes
  FILE-MANIFEST.csv        every file, pixel dimensions, usage
  VALIDATION.txt           machine-readable-format check summary
  RIGHTS.md                originality / licensing notes
  LICENSE                  Apache License 2.0
  OFL-Space-Grotesk.txt     upstream font licence
```

### Windows
Set the executable resource icon to windows/kvmux.ico (16, 20, 24, 32, 40, 48, 64, 256 px).
The 256 entry is PNG; the smaller entries are 32-bit BGRA DIBs with AND masks. The PNG frames are provided for reproducibility and inspection.
For Inno Setup, assign the 164×314 side image to WizardImageFile, and the 55×58 header image to WizardSmallImageFile (2x equivalents available). Use the format supported by your target Inno Setup build.

### macOS
Use macos/kvmux.icns as the app bundle icon, or run `iconutil -c icns kvmux.iconset` on macOS if you prefer Apple's tool. The iconset contains each requested 16, 32, 128, 256 and 512 point 1x/2x file. The 1024 master has a legacy macOS rounded-square image occupying 824×824 pixels, centred with a 100px transparent outer margin and a 185px corner radius; an editable SVG is included. This is a legacy .icns style shape as requested (approximate legacy template geometry), not a macOS 26 Icon Composer layered asset; newer macOS versions may apply further system masking.
The DMG art is 660×400 (also 1320×800) with suggested Finder icon centres (172,200) for kvmux and (488,200) for Applications, icon size 128px. No folder or app icon is baked into the background. Set the Finder window and icon positions when building the DMG. Verify in your target Finder appearance; it is a light background.

### Linux
Copy linux/hicolor contents under the platform's hicolor icon theme directory (e.g. ~/.local/share/icons/hicolor or share/icons/hicolor in your package). Desktop file: `Icon=kvmux`.
The scalable icon has transparent background and contains only vector path geometry.

### In-app and tray
Files in 2x are named by logical size: for example kvmux-16@2x.png is 32×32 physical pixels. The program does not need SVG rendering. Plain, connected and agent-control are independent monochrome glyphs in each size. Use black or white for manual selection; macOS template APIs recolour them from alpha.

### Web / GitHub
Use web/favicon.svg with favicon.ico fallback; use apple-touch-icon.png for iOS and kvmux-192.png / kvmux-512.png in a web app manifest. The GitHub avatar is dark and padded for a circular crop. The social preview uses the tagline “Many machines. One console.” The two README SVGs have actual dark/light backgrounds; the transparent master lockups are available for theme-dependent embedding as alternatives.

All output dimensions and usage are listed in FILE-MANIFEST.csv. No native Windows, macOS or Linux GUI installation test was performed here; file structure and decoded pixel dimensions are validated separately (see VALIDATION.txt).
