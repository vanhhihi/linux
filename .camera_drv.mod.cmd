savedcmd_camera_drv.mod := printf '%s\n'   camera_drv.o | awk '!x[$$0]++ { print("./"$$0) }' > camera_drv.mod
