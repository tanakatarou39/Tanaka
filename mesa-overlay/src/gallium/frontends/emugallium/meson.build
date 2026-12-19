# emugallium frontend (static part). Added by dolphin-gallium overlay.
libemugallium_st = static_library(
  'emugallium_st',
  files('emug_device.c', 'emug_shader.c', 'emug_state.c', 'emug_stream.c'),
  gnu_symbol_visibility : 'hidden',
  include_directories : [ inc_include, inc_src, inc_util, inc_gallium, inc_gallium_aux ],
  dependencies : [ idep_mesautil, idep_nir, idep_vtn ],
)
