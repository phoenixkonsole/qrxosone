# GDK backend for AROS 64 (QRX OS One 64): Intuition windows, see gdkaros-server.c
gdk_aros_sources = files(
  'gdkcursor-aros.c',
  'gdkdevice-aros.c',
  'gdkdevicemanager-aros.c',
  'gdkdisplay-aros.c',
  'gdkdnd-aros.c',
  'gdkeventsource.c',
  'gdkglobals-aros.c',
  'gdkkeys-aros.c',
  'gdkmonitor-aros.c',
  'gdkproperty-aros.c',
  'gdkscreen-aros.c',
  'gdkselection-aros.c',
  'gdktestutils-aros.c',
  'gdkvisual-aros.c',
  'gdkwindow-aros.c',
  'gdkaros-server.c',
)

gdk_aros_public_headers = files(
  'gdkarosdisplay.h',
  'gdkaroswindow.h',
  'gdkaroscursor.h',
  'gdkarosmonitor.h',
  'gdkarosvisual.h',
)

install_headers(gdk_aros_public_headers, subdir: 'gtk-3.0/gdk/aros/')
install_headers('gdkaros.h', subdir: 'gtk-3.0/gdk/')

gdk_aros_deps = []

libgdk_aros = static_library('gdk-aros',
  gdk_aros_sources, gdkconfig, gdkenum_h,
  include_directories: [confinc, gdkinc],
  c_args: [
    '-DGDK_COMPILATION',
    '-DG_LOG_DOMAIN="Gdk"',
  ] + common_cflags,
  link_args: common_ldflags,
  dependencies: [gdk_deps, gdk_aros_deps])
