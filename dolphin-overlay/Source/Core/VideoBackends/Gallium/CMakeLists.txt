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
PRIVATE
  ${EMUGALLIUM_LIBRARY}
)
