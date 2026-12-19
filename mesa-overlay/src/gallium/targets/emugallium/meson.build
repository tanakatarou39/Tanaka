# libemugallium.so: emugallium frontend + every enabled Gallium driver,
# statically linked from this pinned Mesa tree (same pattern as lavapipe/teflon).
libemugallium = shared_library(
  get_option('emugallium-name'),
  [ 'emug_target.c' ],
  include_directories : [ inc_src, inc_util, inc_include, inc_gallium, inc_gallium_aux,
                          inc_gallium_winsys, inc_gallium_drivers ],
  link_whole : [ libemugallium_st ],
  # libgalliumvl_stub: radeonsi references the video layer even with video off.
  link_with : [ libpipe_loader_static, libgallium, libgalliumvl_stub, libwsw, libswdri, libws_null, libswkmsdri ],
  gnu_symbol_visibility : 'hidden',
  # build id: ir3's shader disk cache keys on it (the NDK clang does not add one by itself)
  link_args : [ ld_args_build_id, ld_args_gc_sections, '-Wl,--version-script=' + join_paths(meson.current_source_dir(), 'emugallium.sym') ],
  link_depends : files('emugallium.sym'),
  dependencies : [
    dep_libdrm, dep_llvm, dep_thread, idep_xmlconfig, idep_mesautil, idep_nir, idep_vtn,
    driver_swrast, driver_r300, driver_r600, driver_radeonsi, driver_nouveau,
    driver_kmsro, driver_v3d, driver_vc4, driver_freedreno, driver_etnaviv,
    driver_tegra, driver_i915, driver_svga, driver_virgl,
    driver_panfrost, driver_iris, driver_lima, driver_zink, driver_d3d12,
    driver_asahi, driver_crocus,
  ],
  install : true,
)
