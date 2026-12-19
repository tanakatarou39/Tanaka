add_library(videogallium
  GalliumBackend.cpp
  GalliumGfx.cpp
  GalliumGfx.h
  GalliumObjects.cpp
  GalliumObjects.h
  VideoBackend.h
)

target_include_directories(videogallium PUBLIC ${EMUGALLIUM_INCLUDE_DIR})

target_link_libraries(videogallium
PUBLIC
  common
  videocommon
  videonull
)

if(EMUGALLIUM_DLOPEN)
  # Android: load libemugallium at run time, so Dolphin starts without it.
  if(NOT EMUGALLIUM_DLOPEN_NAME)
    set(EMUGALLIUM_DLOPEN_NAME "libemugallium_dolphin.so")
  endif()
  target_sources(videogallium PRIVATE EmugLoader.c EmugLoader.h)
  target_compile_definitions(videogallium PRIVATE
    EMUGALLIUM_DLOPEN EMUGALLIUM_DLOPEN_NAME="${EMUGALLIUM_DLOPEN_NAME}")
  target_link_libraries(videogallium PRIVATE ${CMAKE_DL_LIBS})
else()
  target_link_libraries(videogallium PRIVATE ${EMUGALLIUM_LIBRARY})
endif()
