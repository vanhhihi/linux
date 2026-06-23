// SPDX-License-Identifier: GPL-2.0
/*
 * camera_drv.c — Virtual V4L2 Camera Driver
 *
 * Stack hoàn chỉnh:
 *   User Code
 *      ↓  open("/dev/video0") + ioctl + mmap
 *   V4L2 Core (kernel)
 *      ↓  gọi các ops bên dưới
 *   [FILE NÀY] — camera_drv.ko
 *      ↓  (hardware thật: USB/CSI interrupt; virtual: timer)
 *   Hardware / Giả lập
 *
 * Build:   make -C /lib/modules/$(uname -r)/build M=$(pwd) modules
 * Load:    sudo insmod camera_drv.ko
 * Verify:  dmesg | tail -10  &&  ls /dev/video*
 * Unload:  sudo rmmod camera_drv
 */

#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>         /* kmalloc / kzalloc                     */
#include <linux/timer.h>
#include <linux/jiffies.h>      /* msecs_to_jiffies                      */
#include <linux/videodev2.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-event.h>
#include <media/videobuf2-vmalloc.h>

#include "camera_drv.h"

/* ═══════════════════════════════════════════════════════════════
 * MODULE METADATA
 * ═══════════════════════════════════════════════════════════════ */

/* Global device instance (single camera; multi-camera dùng array) */
static struct cam_dev *g_cam;
static struct platform_device *g_pdev; /* giả lập "hardware" platform   */


/* ═══════════════════════════════════════════════════════════════
 * PHẦN A: VIDEOBUF2 OPERATIONS
 *
 * videobuf2 (vb2) là framework quản lý buffer giữa kernel và
 * userspace.  Driver implement các callback bên dưới để vb2
 * biết cách cấp phát, xác nhận, bắt đầu/dừng stream.
 * ═══════════════════════════════════════════════════════════════ */

/*
 * A1. queue_setup — vb2 hỏi: "cần bao nhiêu buffer, mỗi cái bao nhiêu plane?"
 *
 *  Được gọi khi userspace chạy VIDIOC_REQBUFS.
 *  Driver trả về:
 *    - *nbuffers: số buffer (tối thiểu CAM_MIN_BUFFERS)
 *    - *nplanes:  số memory plane (YUYV = 1 plane)
 *    - sizes[0]:  kích thước mỗi plane tính bằng bytes
 */
static int cam_queue_setup(struct vb2_queue *q,
                           unsigned int *nbuffers,
                           unsigned int *nplanes,
                           unsigned int sizes[],
                           struct device *alloc_devs[])
{
    struct cam_dev *cam = vb2_get_drv_priv(q);
    unsigned int size   = cam_frame_size(cam);  /* width × height × bpp  */

    /* Đảm bảo userspace không xin ít hơn mức tối thiểu */
    if (*nbuffers < CAM_MIN_BUFFERS)
        *nbuffers = CAM_MIN_BUFFERS;

    /* YUYV: 1 plane duy nhất chứa toàn bộ dữ liệu pixel */
    *nplanes   = 1;
    sizes[0]   = size;

    dev_dbg(cam->dev, "queue_setup: %u buffers, %u bytes each\n",
            *nbuffers, size);
    return 0;
}

/*
 * A2. buf_prepare — chuẩn bị buffer trước khi dùng
 *
 *  Được gọi mỗi khi một buffer chuẩn bị được enqueue.
 *  Driver kiểm tra kích thước buffer có đủ không.
 */
static int cam_buf_prepare(struct vb2_buffer *vb)
{
    struct cam_dev *cam = vb2_get_drv_priv(vb->vb2_queue);
    unsigned long size  = cam_frame_size(cam);

    if (vb2_plane_size(vb, 0) < size) {
        dev_err(cam->dev, "buffer too small (%lu < %lu)\n",
                vb2_plane_size(vb, 0), size);
        return -EINVAL;
    }

    /* Báo cho vb2 biết có bao nhiêu bytes hợp lệ trong plane 0 */
    vb2_set_plane_payload(vb, 0, size);
    return 0;
}

/*
 * A3. buf_queue — nhận buffer từ userspace, đưa vào danh sách nội bộ
 *
 *  Userspace gọi VIDIOC_QBUF → vb2 gọi buf_queue.
 *  Driver thêm buffer vào buf_list; timer sẽ lấy ra để fill dữ liệu.
 */
static void cam_buf_queue(struct vb2_buffer *vb)
{
    struct cam_dev    *cam = vb2_get_drv_priv(vb->vb2_queue);
    struct cam_buffer *buf = to_cam_buf(vb);
    unsigned long      flags;

    spin_lock_irqsave(&cam->buf_lock, flags);
    list_add_tail(&buf->list, &cam->buf_list);
    spin_unlock_irqrestore(&cam->buf_lock, flags);
}

/*
 * A4. start_streaming — bắt đầu luồng capture
 *
 *  Userspace gọi VIDIOC_STREAMON → vb2 gọi start_streaming.
 *  Driver kích hoạt timer (giả lập hardware interrupt).
 *  Trên hardware thật: enable DMA engine, bật sensor clock, v.v.
 */
static int cam_start_streaming(struct vb2_queue *q, unsigned int count)
{
    struct cam_dev *cam = vb2_get_drv_priv(q);

    cam->state    = CAM_STATE_STREAMING;
    cam->sequence = 0;

    /* Lên lịch timer: sau frame_interval_ms sẽ bắn lần đầu */
    mod_timer(&cam->fimer,
              jiffies + msecs_to_jiffies(cam->frame_interval_ms));

    dev_info(cam->dev, "streaming started (%ux%u @ %u fps)\n",
             cam->fmt.width, cam->fmt.height,
             1000 / cam->frame_interval_ms);
    return 0;
}

/*
 * A5. stop_streaming — dừng luồng capture
 *
 *  Userspace gọi VIDIOC_STREAMOFF → vb2 gọi stop_streaming.
 *  Driver hủy timer và trả lại tất cả buffer còn trong queue.
 */
static void cam_stop_streaming(struct vb2_queue *q)
{
    struct cam_dev    *cam = vb2_get_drv_priv(q);
    struct cam_buffer *buf, *tmp;
    unsigned long      flags;

    cam->state = CAM_STATE_IDLE;

    /* Hủy timer: không gửi frame mới nữa */
    del_timer_sync(&cam->fimer);

    /* Trả lại tất cả buffer chưa dùng về cho vb2 với state ERROR */
    spin_lock_irqsave(&cam->buf_lock, flags);
    list_for_each_entry_safe(buf, tmp, &cam->buf_list, list) {
        list_del(&buf->list);
        vb2_buffer_done(&buf->vb, VB2_BUF_STATE_ERROR);
    }
    spin_unlock_irqrestore(&cam->buf_lock, flags);

    dev_info(cam->dev, "streaming stopped (total frames: %d)\n",
             cam->sequence);
}

/* Tập hợp tất cả vb2 callbacks vào một struct */
static const struct vb2_ops cam_vb2_ops = {
    .queue_setup     = cam_queue_setup,
    .buf_prepare     = cam_buf_prepare,
    .buf_queue       = cam_buf_queue,
    .start_streaming = cam_start_streaming,
    .stop_streaming  = cam_stop_streaming,
    .wait_prepare    = vb2_ops_wait_prepare,  /* unlock mutex khi wait  */
    .wait_finish     = vb2_ops_wait_finish,   /* lock lại sau khi wait  */
};


/* ═══════════════════════════════════════════════════════════════
 * PHẦN B: GIẢ LẬP HARDWARE — TIMER & FILL BUFFER
 *
 * Thay thế hardware interrupt bằng kernel timer.
 * Mỗi tick = một frame mới được "capture".
 * ═══════════════════════════════════════════════════════════════ */

/*
 * B1. cam_fill_buffer — ghi dữ liệu pixel vào buffer
 *
 *  Trên hardware thật: DMA tự copy từ sensor FIFO vào RAM.
 *  Ở đây: tạo pattern YUYV đơn giản (gradient theo frame number)
 *  để userspace có thể nhìn thấy ảnh thay đổi theo thời gian.
 *
 *  YUYV format: [Y0][U][Y1][V] cho mỗi 2 pixel liền kề
 *  Y = luminance (độ sáng), U/V = chrominance (màu sắc)
 */
void cam_fill_buffer(struct cam_dev *cam, struct cam_buffer *buf)
{
    void    *vaddr = vb2_plane_vaddr(&buf->vb, 0); /* virtual address     */
    u8      *ptr   = (u8 *)vaddr;
    u32      width = cam->fmt.width;
    u32      height= cam->fmt.height;
    u8       y_val, u_val, v_val;
    u32      row, col;

    if (!vaddr)
        return;

    /*
     * Tạo pattern: gradient dọc + dịch theo frame (hiệu ứng chuyển động)
     * Giúp test userspace thấy ảnh thực sự thay đổi mỗi frame.
     */
    for (row = 0; row < height; row++) {
        /* Y tăng dần theo chiều dọc + offset theo frame */
        y_val = (u8)((row + cam->sequence * 4) % 256);
        /* U, V tạo màu sắc khác nhau mỗi frame */
        u_val = (u8)(128 + cam->sequence % 64);
        v_val = (u8)(128 - cam->sequence % 64);

        for (col = 0; col < width; col += 2) {
            /* Byte 0: Y0 — luminance pixel trái  */
            *ptr++ = y_val;
            /* Byte 1: U  — Cb chroma shared      */
            *ptr++ = u_val;
            /* Byte 2: Y1 — luminance pixel phải  */
            *ptr++ = (u8)(y_val + 30 < 255 ? y_val + 30 : 255);
            /* Byte 3: V  — Cr chroma shared      */
            *ptr++ = v_val;
        }
    }
}

/*
 * B2. cam_timer_callback — giả lập hardware frame interrupt
 *
 *  Được kernel gọi mỗi frame_interval_ms milliseconds.
 *  Luồng thực thi:
 *    1. Lấy buffer đầu tiên trong buf_list
 *    2. Fill dữ liệu pixel vào buffer
 *    3. Đánh timestamp + sequence number
 *    4. Trả buffer về vb2 với state DONE (userspace có thể DQBUF)
 *    5. Đặt lại timer cho frame tiếp theo
 */
void cam_timer_callback(struct timer_list *t)
{
    struct cam_dev    *cam = from_timer(cam, t, fimer);
    struct cam_buffer *buf;
    unsigned long      flags;

    /* Lấy buffer đầu hàng đợi */
    spin_lock_irqsave(&cam->buf_lock, flags);
    if (list_empty(&cam->buf_list)) {
        /* Không có buffer nào: userspace chưa QBUF, bỏ qua frame này */
        spin_unlock_irqrestore(&cam->buf_lock, flags);
        goto reschedule;
    }
    buf = list_first_entry(&cam->buf_list, struct cam_buffer, list);
    list_del(&buf->list);
    spin_unlock_irqrestore(&cam->buf_lock, flags);

    /* Fill dữ liệu ảnh vào buffer */
    cam_fill_buffer(cam, buf);

    /* Gán metadata cho frame */
    buf->vb.sequence  = cam->sequence++;
    /* Timestamp: thời điểm "capture" (dùng cho sync audio/video) */
    buf->vb.timestamp = ktime_get_ns();

    /* Báo vb2: buffer đã sẵn sàng, userspace có thể dequeue */
    vb2_buffer_done(&buf->vb, VB2_BUF_STATE_DONE);

reschedule:
    /* Chỉ đặt lại timer nếu vẫn đang stream */
    if (cam->state == CAM_STATE_STREAMING)
        mod_timer(&cam->fimer,
                  jiffies + msecs_to_jiffies(cam->frame_interval_ms));
}


/* ═══════════════════════════════════════════════════════════════
 * PHẦN C: V4L2 IOCTL OPERATIONS
 *
 * Userspace giao tiếp với driver qua ioctl().
 * Driver implement từng lệnh ioctl tại đây.
 * Các lệnh quan trọng nhất cho CV pipeline:
 *   QUERYCAP → ENUM_FMT → S_FMT → REQBUFS → QBUF → STREAMON
 *   → (loop: DQBUF → xử lý → QBUF) → STREAMOFF
 * ═══════════════════════════════════════════════════════════════ */

/*
 * C1. VIDIOC_QUERYCAP — "driver này có khả năng gì?"
 *  Userspace gọi đầu tiên để kiểm tra driver.
 */
static int cam_ioctl_querycap(struct file *file, void *priv,
                              struct v4l2_capability *cap)
{
    struct cam_dev *cam = video_drvdata(file);

    strscpy(cap->driver, DRIVER_NAME,       sizeof(cap->driver));
    strscpy(cap->card,   "Virtual CV Cam",  sizeof(cap->card));
    snprintf(cap->bus_info, sizeof(cap->bus_info),
             "platform:%s-%d", DRIVER_NAME, cam->index);

    /* Khai báo khả năng: capture + streaming (mmap/userptr) */
    cap->device_caps  = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
    cap->capabilities = cap->device_caps | V4L2_CAP_DEVICE_CAPS;
    return 0;
}

/*
 * C2. VIDIOC_ENUM_FMT — liệt kê các format driver hỗ trợ
 *  Userspace dùng để biết có thể dùng format nào.
 */
static int cam_ioctl_enum_fmt(struct file *file, void *priv,
                              struct v4l2_fmtdesc *f)
{
    /* Driver này chỉ hỗ trợ 1 format: YUYV (index 0) */
    if (f->index != 0)
        return -EINVAL;

    f->pixelformat = CAM_DEFAULT_FORMAT;
    strscpy(f->description, "YUYV 4:2:2", sizeof(f->description));
    return 0;
}

/*
 * C3. VIDIOC_G_FMT — lấy format hiện tại
 */
static int cam_ioctl_g_fmt(struct file *file, void *priv,
                           struct v4l2_format *f)
{
    struct cam_dev        *cam = video_drvdata(file);
    struct v4l2_pix_format *pix = &f->fmt.pix;

    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE)
        return -EINVAL;

    pix->width        = cam->fmt.width;
    pix->height       = cam->fmt.height;
    pix->pixelformat  = cam->fmt.pixelformat;
    pix->field        = cam->fmt.field;
    pix->bytesperline = cam->fmt.bytesperline;
    pix->sizeimage    = cam->fmt.sizeimage;
    pix->colorspace   = cam->fmt.colorspace;
    return 0;
}

/*
 * C4. VIDIOC_S_FMT — userspace yêu cầu đặt format
 *  Driver điều chỉnh về format nó thực sự hỗ trợ.
 */
static int cam_ioctl_s_fmt(struct file *file, void *priv,
                           struct v4l2_format *f)
{
    struct cam_dev        *cam = video_drvdata(file);
    struct v4l2_pix_format *pix = &f->fmt.pix;

    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE)
        return -EINVAL;

    /* Không cho thay format khi đang stream */
    if (vb2_is_busy(&cam->queue))
        return -EBUSY;

    /*
     * Điều chỉnh (clamp) về giá trị driver hỗ trợ.
     * Driver thật sẽ negotiate với sensor qua I2C ở đây.
     */
    pix->width       = clamp(pix->width,  (u32)1, (u32)1920);
    pix->height      = clamp(pix->height, (u32)1, (u32)1080);
    pix->pixelformat = CAM_DEFAULT_FORMAT; /* chỉ hỗ trợ YUYV  */
    pix->field       = V4L2_FIELD_NONE;
    pix->colorspace  = V4L2_COLORSPACE_SRGB;
    pix->bytesperline= pix->width * CAM_BYTES_PER_PIXEL;
    pix->sizeimage   = pix->bytesperline * pix->height;

    /* Lưu vào cam_dev */
    cam->fmt.width        = pix->width;
    cam->fmt.height       = pix->height;
    cam->fmt.pixelformat  = pix->pixelformat;
    cam->fmt.field        = pix->field;
    cam->fmt.bytesperline = pix->bytesperline;
    cam->fmt.sizeimage    = pix->sizeimage;
    cam->fmt.colorspace   = pix->colorspace;

    dev_dbg(cam->dev, "format set: %ux%u YUYV (%u bytes/frame)\n",
            cam->fmt.width, cam->fmt.height, cam->fmt.sizeimage);
    return 0;
}

/*
 * C5. VIDIOC_TRY_FMT — thử format mà không đặt
 *  Giống S_FMT nhưng không lưu kết quả.
 */
static int cam_ioctl_try_fmt(struct file *file, void *priv,
                             struct v4l2_format *f)
{
    /* Tái sử dụng logic S_FMT (không thực sự lưu vì s_fmt check busy) */
    return cam_ioctl_s_fmt(file, priv, f);
}

/*
 * C6. VIDIOC_ENUM_FRAMESIZES — liệt kê các resolution hỗ trợ
 */
static int cam_ioctl_enum_framesizes(struct file *file, void *priv,
                                     struct v4l2_frmsizeenum *fsize)
{
    static const struct { u32 w, h; } sizes[] = {
        { 320,  240 },  /* QVGA  */
        { 640,  480 },  /* VGA   */
        { 1280, 720 },  /* HD    */
        { 1920, 1080},  /* FHD   */
    };

    if (fsize->pixel_format != CAM_DEFAULT_FORMAT)
        return -EINVAL;
    if (fsize->index >= ARRAY_SIZE(sizes))
        return -EINVAL;

    fsize->type                 = V4L2_FRMSIZE_TYPE_DISCRETE;
    fsize->discrete.width       = sizes[fsize->index].w;
    fsize->discrete.height      = sizes[fsize->index].h;
    return 0;
}

/* Tập hợp tất cả ioctl handlers */
static const struct v4l2_ioctl_ops cam_ioctl_ops = {
    .vidioc_querycap            = cam_ioctl_querycap,
    .vidioc_enum_fmt_vid_cap    = cam_ioctl_enum_fmt,
    .vidioc_g_fmt_vid_cap       = cam_ioctl_g_fmt,
    .vidioc_s_fmt_vid_cap       = cam_ioctl_s_fmt,
    .vidioc_try_fmt_vid_cap     = cam_ioctl_try_fmt,
    .vidioc_enum_framesizes     = cam_ioctl_enum_framesizes,
    /* vb2 tự xử lý các ioctl buffer (REQBUFS/QBUF/DQBUF/STREAMON…) */
    .vidioc_reqbufs             = vb2_ioctl_reqbufs,
    .vidioc_querybuf            = vb2_ioctl_querybuf,
    .vidioc_qbuf                = vb2_ioctl_qbuf,
    .vidioc_dqbuf               = vb2_ioctl_dqbuf,
    .vidioc_streamon            = vb2_ioctl_streamon,
    .vidioc_streamoff           = vb2_ioctl_streamoff,
    .vidioc_expbuf              = vb2_ioctl_expbuf,
};


/* ═══════════════════════════════════════════════════════════════
 * PHẦN D: FILE OPERATIONS
 *
 * Xử lý open() / release() / mmap() từ userspace.
 * poll() cho phép select/epoll (non-blocking frame wait).
 * ═══════════════════════════════════════════════════════════════ */

static int cam_fops_open(struct file *file)
{
    struct cam_dev *cam = video_drvdata(file);
    int ret;

    /* v4l2_fh_open: quản lý file handle, hỗ trợ multi-open */
    ret = v4l2_fh_open(file);
    if (ret)
        return ret;

    dev_dbg(cam->dev, "device opened\n");
    return 0;
}

static int cam_fops_release(struct file *file)
{
    struct cam_dev *cam = video_drvdata(file);

    /* Nếu process này đang stream → tự động dừng */
    vb2_fop_release(file);
    dev_dbg(cam->dev, "device released\n");
    return 0;
}

static const struct v4l2_file_operations cam_fops = {
    .owner          = THIS_MODULE,
    .open           = cam_fops_open,
    .release        = cam_fops_release,
    .poll           = vb2_fop_poll,          /* select/epoll support    */
    .unlocked_ioctl = video_ioctl2,          /* V4L2 ioctl dispatcher   */
    .mmap           = vb2_fop_mmap,          /* mmap buffer sang user   */
    .read           = vb2_fop_read,          /* read() fallback         */
};


/* ═══════════════════════════════════════════════════════════════
 * PHẦN E: DEVICE INIT / PROBE / REMOVE
 *
 * probe()  — gọi khi kernel phát hiện hardware phù hợp
 * remove() — gọi khi driver bị gỡ hoặc hardware rút ra
 * ═══════════════════════════════════════════════════════════════ */

/*
 * E1. Khởi tạo vb2_queue
 */
int cam_queue_init(struct cam_dev *cam)
{
    struct vb2_queue *q = &cam->queue;

    q->type            = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    q->io_modes        = VB2_MMAP | VB2_USERPTR | VB2_READ;
    q->dev             = cam->dev;
    q->drv_priv        = cam;              /* lấy lại bằng vb2_get_drv_priv */
    q->buf_struct_size = sizeof(struct cam_buffer); /* cấp phát đủ cho wrapper */
    q->ops             = &cam_vb2_ops;
    q->mem_ops         = &vb2_vmalloc_memops; /* dùng vmalloc (không cần DMA) */
    q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
    q->min_buffers_needed = CAM_MIN_BUFFERS;
    q->lock            = &cam->lock;       /* serialize với ioctl lock   */

    return vb2_queue_init(q);
}

/*
 * E2. probe — điểm vào chính của driver
 *
 *  Được gọi bởi kernel khi tìm thấy device phù hợp.
 *  Thứ tự init quan trọng: v4l2_device → vb2_queue → video_device → register
 */
static int cam_probe(struct platform_device *pdev)
{
    struct cam_dev *cam;
    int ret;

    /* Cấp phát và zero-init struct cam_dev */
    cam = kzalloc(sizeof(*cam), GFP_KERNEL);
    if (!cam)
        return -ENOMEM;

    cam->dev   = &pdev->dev;
    cam->index = 0;
    platform_set_drvdata(pdev, cam);
    g_cam = cam;

    /* --- Khởi tạo synchronization primitives --- */
    mutex_init(&cam->lock);
    spin_lock_init(&cam->buf_lock);
    INIT_LIST_HEAD(&cam->buf_list);

    /* --- Đặt format mặc định --- */
    cam->fmt.width        = CAM_DEFAULT_WIDTH;
    cam->fmt.height       = CAM_DEFAULT_HEIGHT;
    cam->fmt.pixelformat  = CAM_DEFAULT_FORMAT;
    cam->fmt.field        = V4L2_FIELD_NONE;
    cam->fmt.colorspace   = V4L2_COLORSPACE_SRGB;
    cam->fmt.bytesperline = CAM_DEFAULT_WIDTH * CAM_BYTES_PER_PIXEL;
    cam->fmt.sizeimage    = cam->fmt.bytesperline * CAM_DEFAULT_HEIGHT;
    cam->frame_interval_ms= 1000 / CAM_DEFAULT_FPS;   /* 33ms @ 30fps    */
    cam->state            = CAM_STATE_IDLE;

    /* --- Bước 1: đăng ký với V4L2 core --- */
    ret = v4l2_device_register(cam->dev, &cam->v4l2_dev);
    if (ret) {
        dev_err(cam->dev, "v4l2_device_register failed: %d\n", ret);
        goto err_free;
    }

    /* --- Bước 2: khởi tạo videobuf2 queue --- */
    ret = cam_queue_init(cam);
    if (ret) {
        dev_err(cam->dev, "vb2_queue_init failed: %d\n", ret);
        goto err_v4l2;
    }

    /* --- Bước 3: cấu hình video_device (đại diện /dev/video0) --- */
    cam->vdev.v4l2_dev    = &cam->v4l2_dev;
    cam->vdev.fops        = &cam_fops;
    cam->vdev.ioctl_ops   = &cam_ioctl_ops;
    cam->vdev.release     = video_device_release_empty; /* không free ở đây */
    cam->vdev.queue       = &cam->queue;
    cam->vdev.lock        = &cam->lock;
    cam->vdev.device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
    strscpy(cam->vdev.name, "Virtual CV Camera", sizeof(cam->vdev.name));

    /* Trỏ drvdata để video_drvdata(file) hoạt động */
    video_set_drvdata(&cam->vdev, cam);

    /* --- Bước 4: đăng ký video device → tạo /dev/video0 --- */
    ret = video_register_device(&cam->vdev, VFL_TYPE_VIDEO, -1);
    if (ret) {
        dev_err(cam->dev, "video_register_device failed: %d\n", ret);
        goto err_v4l2;
    }

    /* --- Bước 5: khởi tạo timer giả lập hardware interrupt --- */
    timer_setup(&cam->fimer, cam_timer_callback, 0);

    dev_info(cam->dev,
             "[%s] probed: /dev/%s ready (%ux%u YUYV @ %ufps)\n",
             DRIVER_NAME,
             video_device_node_name(&cam->vdev),
             cam->fmt.width, cam->fmt.height,
             1000 / cam->frame_interval_ms);
    return 0;

err_v4l2:
    v4l2_device_unregister(&cam->v4l2_dev);
err_free:
    kfree(cam);
    return ret;
}

/*
 * E3. remove — dọn dẹp khi rmmod hoặc hardware disconnect
 */
static int cam_remove(struct platform_device *pdev)
{
    struct cam_dev *cam = platform_get_drvdata(pdev);

    del_timer_sync(&cam->fimer);             /* đảm bảo timer không còn chạy */
    video_unregister_device(&cam->vdev);     /* xóa /dev/video0              */
    v4l2_device_unregister(&cam->v4l2_dev);  /* hủy đăng ký V4L2            */
    kfree(cam);

    dev_info(&pdev->dev, "[%s] removed\n", DRIVER_NAME);
    return 0;
}


/* ═══════════════════════════════════════════════════════════════
 * PHẦN F: MODULE INIT / EXIT
 *
 * Platform device dùng để giả lập hardware (không cần USB/PCI).
 * Driver thật với USB camera sẽ dùng usb_register() thay thế.
 * ═══════════════════════════════════════════════════════════════ */

static struct platform_driver cam_platform_driver = {
    .probe  = cam_probe,
    .remove = cam_remove,
    .driver = {
        .name  = DRIVER_NAME,
        .owner = THIS_MODULE,
    },
};

static int __init cam_module_init(void)
{
    int ret;

    pr_info("[%s] loading v%s\n", DRIVER_NAME, DRIVER_VERSION);

    /* Tạo platform device giả lập hardware */
    g_pdev = platform_device_register_simple(DRIVER_NAME, 0, NULL, 0);
    if (IS_ERR(g_pdev))
        return PTR_ERR(g_pdev);

    /* Đăng ký platform driver */
    ret = platform_driver_register(&cam_platform_driver);
    if (ret) {
        platform_device_unregister(g_pdev);
        return ret;
    }

    pr_info("[%s] loaded successfully\n", DRIVER_NAME);
    return 0;
}

static void __exit cam_module_exit(void)
{
    platform_driver_unregister(&cam_platform_driver);
    platform_device_unregister(g_pdev);
    pr_info("[%s] unloaded\n", DRIVER_NAME);
}

module_init(cam_module_init);
module_exit(cam_module_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Your Name");
MODULE_DESCRIPTION("Virtual V4L2 Camera Driver for CV");
MODULE_VERSION("1.0.0");