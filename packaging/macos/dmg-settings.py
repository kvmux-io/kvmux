# SPDX-License-Identifier: Apache-2.0
# How the macOS disk image looks when it is opened: the brand's background, the app on the left
# and the Applications folder on the right. For dmgbuild:
#
#   dmgbuild -s packaging/macos/dmg-settings.py -D app=path/to/kvmux.app \
#       -D background=branding/installer/macos/dmg-background-660x400.png kvmux out.dmg
#
# The build only takes the layout from the image this makes (the Finder's .DS_Store file and the
# background picture): the image that ships is made later, from the signed app.
import os.path

app = defines["app"]  # noqa: F821 (dmgbuild provides it)

format = "UDZO"
files = [app]
symlinks = {"Applications": "/Applications"}
# dmgbuild finds the @2x picture beside this one, for dense screens.
background = defines["background"]  # noqa: F821
window_rect = ((200, 120), (660, 400))
default_view = "icon-view"
show_status_bar = False
show_tab_view = False
show_toolbar = False
show_pathbar = False
show_sidebar = False
arrange_by = None
icon_size = 128
text_size = 13
# The places the background was drawn for.
icon_locations = {os.path.basename(app): (172, 200), "Applications": (488, 200)}
