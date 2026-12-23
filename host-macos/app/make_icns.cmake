# SPDX-License-Identifier: GPL-3.0-only
# cmake -DSOURCE=<512 px png> -DOUTPUT=<x.icns> -P make_icns.cmake
get_filename_component(_dir ${OUTPUT} DIRECTORY)
set(_set ${_dir}/AppIcon.iconset)
file(REMOVE_RECURSE ${_set})
file(MAKE_DIRECTORY ${_set})
foreach(entry 16:16x16 32:16x16@2x 32:32x32 64:32x32@2x 128:128x128 256:128x128@2x 256:256x256 512:256x256@2x
    512:512x512)
  string(REPLACE ":" ";" entry ${entry})
  list(GET entry 0 pixels)
  list(GET entry 1 name)
  execute_process(COMMAND sips -z ${pixels} ${pixels} ${SOURCE} --out ${_set}/icon_${name}.png
    OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
endforeach()
execute_process(COMMAND iconutil -c icns ${_set} -o ${OUTPUT} COMMAND_ERROR_IS_FATAL ANY)
