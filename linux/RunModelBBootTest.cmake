# SPDX-License-Identifier: GPL-2.0-or-later
# Runs the Model B boot smoke test when local ROM fixtures are present.

get_filename_component(executable_directory "${EXECUTABLE}" DIRECTORY)
set(rom_directory "${executable_directory}/data/UserData/BeebFile/BBC")
set(missing_roms "")
foreach(rom IN ITEMS OS12.rom BASIC2.rom DNFS.rom)
    if(NOT EXISTS "${rom_directory}/${rom}")
        list(APPEND missing_roms "${rom}")
    endif()
endforeach()

# A clean checkout can run CTest before the user supplies the boot ROM fixtures.
if(missing_roms)
    list(JOIN missing_roms ", " missing_names)
    message("BeebEmMint boot test skipped: missing Model B ROM fixtures (${missing_names}) in ${rom_directory}")
    return()
endif()

execute_process(COMMAND "${EXECUTABLE}" --smoke-test RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Model B boot smoke test failed (${result}).")
endif()
