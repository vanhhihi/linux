/* SPDX-License-Identifier: GPL-2.0 */
/*
 * camera_drv.h — USB V4L2 Camera Driver Header
 * Version 2.0 — USB driver cho Bison Electronics 5986:212b
 */

#ifndef CAMERA_DRV_H
#define CAMERA_DRV_H

#include <linux/videodev2.h>
#include <media/v4l2-device.h>
#include <media/v4l2-dev.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-core.h>
#include <media/videobuf2-vmalloc.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/list.h>
#include <linux/usb.h>

#define CAM_DEFAULT_FPS      30

/* ─────────────────────────────────────────────
 * CONSTANTS
 * ───────────────────────────────────────────── */
#define DRIVER_NAME          "camera_drv"
#define DRIVER_VERSION       "2.0.0"

#define CAM_DEFAULT_WIDTH    2560
#define CAM_DEFAULT_HEIGHT   1440
#define CAM_DEFAULT_FPS      30
#define CAM_DEFAULT_SIZEIMAGE   (CAM_DEFAULT_WIDTH * CAM_DEFAULT_HEIGHT * 2)

#define CAM_MIN_BUFFERS      4
#define CAM_MAX_BUFFERS      8

/* ─────────────────────────────────────────────
 * BUFFER STRUCT
 * ───────────────────────────────────────────── */
struct cam_buffer {
    struct vb2_buffer   vb;       /* PHẢI là member đầu tiên */
    struct list_head    list;
};

/* ─────────────────────────────────────────────
 * FORMAT STRUCT
 * ───────────────────────────────────────────── */
struct cam_format {
    __u32   width;
    __u32   height;
    __u32   pixelformat;    /* V4L2_PIX_FMT_MJPEG */
    __u32   bytesperline;
    __u32   sizeimage;
    __u32   field;
    __u32   colorspace;
};

/* ─────────────────────────────────────────────
 * DEVICE STATE
 * ───────────────────────────────────────────── */
enum cam_state {
    CAM_STATE_IDLE      = 0,
    CAM_STATE_STREAMING = 1,
    CAM_STATE_ERROR     = 2,
};

/* ─────────────────────────────────────────────
 * HELPER MACROS
 * ───────────────────────────────────────────── */
#define to_cam_buf(vb_ptr) \
    container_of((vb_ptr), struct cam_buffer, vb)

#endif /* CAMERA_DRV_H */