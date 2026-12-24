# The fonts the applications carry, in the repository (assets/fonts: JetBrains Mono v2.304 and the
# Noto symbol fonts, unmodified, with their OFL licenses), checked against their SHA-256 so that a
# changed file is noticed. Nothing is downloaded. MATTERM_FONT_SOURCE_DIR takes them from elsewhere.
option(MATTERM_BUNDLE_FONT "Bundle JetBrains Mono (and the symbol fonts) next to built applications" ON)
set(MATTERM_FONT_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts" CACHE PATH
    "JetBrainsMono-Regular.ttf, OFL.txt, NotoSansSymbols-Regular.ttf, NotoSansSymbols2-Regular.ttf and NOTO-LICENSE.txt")
if(NOT MATTERM_FONT_SOURCE_DIR) # A build folder from before the fonts were in the repository.
    set(MATTERM_FONT_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts" CACHE PATH "" FORCE)
endif()

if(MATTERM_BUNDLE_FONT AND (MATTERM_BUILD_APP OR MATTERM_BUILD_DEMO))
    function(matterm_get_font_asset name hash)
        set(source "${MATTERM_FONT_SOURCE_DIR}/${name}")
        if(NOT EXISTS "${source}")
            message(FATAL_ERROR "Missing font asset: ${source}")
        endif()
        file(SHA256 "${source}" actual)
        if(NOT actual STREQUAL hash)
            message(FATAL_ERROR "Checksum mismatch for ${source}; expected the unmodified pinned file")
        endif()
        set("MATTERM_ASSET_${name}" "${source}" PARENT_SCOPE)
    endfunction()
    matterm_get_font_asset(JetBrainsMono-Regular.ttf a0bf60ef0f83c5ed4d7a75d45838548b1f6873372dfac88f71804491898d138f)
    matterm_get_font_asset(OFL.txt 30f0c136e3c88e422d0791acd97238870f9054a9729bc34cf2ff0d4ed8cac4ad)
    # Symbols JetBrains Mono lacks (⏵ ⏺ ⎿ ✓ ★ and the like, which programs such as Claude Code
    # draw with), tried before the system's fonts (src/render/glyphatlas.cpp): a phone has few.
    matterm_get_font_asset(NotoSansSymbols-Regular.ttf d0e98e9a2c046594c5021437273943be7e79e0fd980fde125279e22302212595)
    matterm_get_font_asset(NotoSansSymbols2-Regular.ttf c4a0a80f0041ce4be81e2478faad22776d23edb98ae3f0d19bd37044820ecf9d)
    matterm_get_font_asset(NOTO-LICENSE.txt f2095b08bed08b23a6fe26112fcd679a2bee3f002eef077eb05d215ed1051bd8)
endif()

function(matterm_application_assets target)
    target_link_libraries(${target} PRIVATE matterm-appsupport)
    if(MATTERM_BUNDLE_FONT)
        # A target runs even when the executable did not relink, so deleted assets
        # are restored by the next build. Generator expression supports multi-config.
        add_custom_target(${target}-font ALL
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/assets/fonts"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MATTERM_ASSET_JetBrainsMono-Regular.ttf}"
                "$<TARGET_FILE_DIR:${target}>/assets/fonts/JetBrainsMono-Regular.ttf"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MATTERM_ASSET_OFL.txt}"
                "$<TARGET_FILE_DIR:${target}>/assets/fonts/OFL.txt"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MATTERM_ASSET_NotoSansSymbols-Regular.ttf}" "${MATTERM_ASSET_NotoSansSymbols2-Regular.ttf}"
                "${MATTERM_ASSET_NOTO-LICENSE.txt}" "$<TARGET_FILE_DIR:${target}>/assets/fonts/"
            DEPENDS "${MATTERM_ASSET_JetBrainsMono-Regular.ttf}" "${MATTERM_ASSET_OFL.txt}"
                    "${MATTERM_ASSET_NotoSansSymbols-Regular.ttf}" "${MATTERM_ASSET_NotoSansSymbols2-Regular.ttf}")
        add_dependencies(${target} ${target}-font)
    endif()
    install(TARGETS ${target} RUNTIME DESTINATION bin)
endfunction()

if(MATTERM_BUNDLE_FONT AND (MATTERM_BUILD_APP OR MATTERM_BUILD_DEMO))
    install(FILES "${MATTERM_ASSET_JetBrainsMono-Regular.ttf}" "${MATTERM_ASSET_OFL.txt}"
        "${MATTERM_ASSET_NotoSansSymbols-Regular.ttf}" "${MATTERM_ASSET_NotoSansSymbols2-Regular.ttf}"
        "${MATTERM_ASSET_NOTO-LICENSE.txt}" DESTINATION bin/assets/fonts)
endif()
