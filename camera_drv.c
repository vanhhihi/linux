// SPDX-License-Identifier: GPL-2.0
/*
 * camera_drv.c — USB UVC Camera Driver v2.1
 *
 * v2.1 so với v2.0:
 *   + Thêm VIDIOC_ENUM_INPUT, G_INPUT, S_INPUT
 *   + Thêm VIDIOC_G_PARM (fix fps warning)
 *   + Fix del_timer_sync → timer_delete_sync
 *   + Fix cam_remove return void
 *   + Fix sequence counter
 *   + Hỗ trợ cả Bison (5986:212b) và DV20 (4c4a:4a55)
 */

#include <linux/module.h>
#include <linux/usb.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/list.h>
#include <linux/videodev2.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-event.h>
#include <media/videobuf2-vmalloc.h>

#include "camera_drv.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Your Name");
MODULE_DESCRIPTION("USB Camera Driver v2.1 for CV");
MODULE_VERSION("2.1.0");

/* ═══════════════════════════════════════════════════════════════
 * USB DEVICE TABLE
 * ═══════════════════════════════════════════════════════════════ */
static const struct usb_device_id cam_usb_id_table[] = {
    { USB_DEVICE(0x5986, 0x212b) },  /* Bison laptop camera  */
    { USB_DEVICE(0x4c4a, 0x4a55) },  /* DV20 USB camera      */
    { }
};
MODULE_DEVICE_TABLE(usb, cam_usb_id_table);

/* ═══════════════════════════════════════════════════════════════
 * CONSTANTS
 * ═══════════════════════════════════════════════════════════════ */
#define CAM_MAX_URBS        8
#define CAM_URB_PACKETS     40
#define CAM_MAX_PKT_SIZE    3072

#define UVC_STREAM_EOF      0x02
#define UVC_STREAM_FID      0x01
#define UVC_STREAM_ERR      0x40

/* ═══════════════════════════════════════════════════════════════
 * URB CONTEXT
 * ═══════════════════════════════════════════════════════════════ */
struct cam_urb_ctx {
    struct urb      *urb;
    struct cam_dev  *cam;
    u8              *transfer_buf;
    dma_addr_t       dma;
};

/* ═══════════════════════════════════════════════════════════════
 * FRAME ASSEMBLER
 * ═══════════════════════════════════════════════════════════════ */
struct cam_frame_assembler {
    u8      *buf;
    size_t   size;
    size_t   max_size;
    u8       fid;
    bool     in_frame;
};

/* ═══════════════════════════════════════════════════════════════
 * MAIN DEVICE STRUCT
 * ═══════════════════════════════════════════════════════════════ */
struct cam_dev {
    /* --- V4L2 --- */
    struct v4l2_device          v4l2_dev;
    struct video_device         vdev;
    struct v4l2_file_operations fops;

    /* --- Buffer management --- */
    struct vb2_queue        queue;
    struct list_head        buf_list;
    spinlock_t              buf_lock;

    /* --- Format --- */
    struct cam_format       fmt;

    /* --- State --- */
    enum cam_state          state;
    struct mutex            lock;
    int                     sequence;
    struct device           *dev;
    int                     index;

    /* --- USB --- */
    struct usb_device       *udev;
    struct usb_interface    *intf;
    int                      iso_endpoint;
    int                      pkt_size;

    /* --- URBs --- */
    struct cam_urb_ctx       urbs[CAM_MAX_URBS];
    int                      n_urbs;

    /* --- Frame assembler --- */
    struct cam_frame_assembler assembler;
};

static struct cam_dev *g_cam;

/* ═══════════════════════════════════════════════════════════════
 * PHẦN A: VIDEOBUF2 OPERATIONS
 * ═══════════════════════════════════════════════════════════════ */

static int cam_queue_setup(struct vb2_queue *q,
                           unsigned int *nbuffers,
                           unsigned int *nplanes,
                           unsigned int sizes[],
                           struct device *alloc_devs[])
{
    struct cam_dev *cam = vb2_get_drv_priv(q);

    if (*nbuffers < CAM_MIN_BUFFERS)
        *nbuffers = CAM_MIN_BUFFERS;

    *nplanes  = 1;
    sizes[0]  = cam->fmt.sizeimage;
    return 0;
}

static int cam_buf_prepare(struct vb2_buffer *vb)
{
    struct cam_dev *cam = vb2_get_drv_priv(vb->vb2_queue);

    if (vb2_plane_size(vb, 0) < cam->fmt.sizeimage) {
        dev_err(cam->dev, "buffer too small\n");
        return -EINVAL;
    }
    vb2_set_plane_payload(vb, 0, cam->fmt.sizeimage);
    return 0;
}

static void cam_buf_queue(struct vb2_buffer *vb)
{
    struct cam_dev    *cam = vb2_get_drv_priv(vb->vb2_queue);
    struct cam_buffer *buf = to_cam_buf(vb);
    unsigned long      flags;

    spin_lock_irqsave(&cam->buf_lock, flags);
    list_add_tail(&buf->list, &cam->buf_list);
    spin_unlock_irqrestore(&cam->buf_lock, flags);
}

static int  cam_submit_urbs(struct cam_dev *cam);
static void cam_kill_urbs(struct cam_dev *cam);

static int cam_start_streaming(struct vb2_queue *q, unsigned int count)
{
    struct cam_dev *cam = vb2_get_drv_priv(q);
    int ret;

    cam->state                  = CAM_STATE_STREAMING;
    cam->sequence               = 0;
    cam->assembler.in_frame     = false;
    cam->assembler.size         = 0;

    ret = cam_submit_urbs(cam);
    if (ret) {
        cam->state = CAM_STATE_IDLE;
        return ret;
    }

    dev_info(cam->dev, "streaming started (%ux%u MJPEG @ 30fps)\n",
             cam->fmt.width, cam->fmt.height);
    return 0;
}

static void cam_stop_streaming(struct vb2_queue *q)
{
    struct cam_dev    *cam = vb2_get_drv_priv(q);
    struct cam_buffer *buf, *tmp;
    unsigned long      flags;

    cam->state = CAM_STATE_IDLE;
    cam_kill_urbs(cam);

    spin_lock_irqsave(&cam->buf_lock, flags);
    list_for_each_entry_safe(buf, tmp, &cam->buf_list, list) {
        list_del(&buf->list);
        vb2_buffer_done(&buf->vb, VB2_BUF_STATE_ERROR);
    }
    spin_unlock_irqrestore(&cam->buf_lock, flags);

    dev_info(cam->dev, "streaming stopped (frames: %d)\n", cam->sequence);
}

static const struct vb2_ops cam_vb2_ops = {
    .queue_setup     = cam_queue_setup,
    .buf_prepare     = cam_buf_prepare,
    .buf_queue       = cam_buf_queue,
    .start_streaming = cam_start_streaming,
    .stop_streaming  = cam_stop_streaming,
    .wait_prepare    = vb2_ops_wait_prepare,
    .wait_finish     = vb2_ops_wait_finish,
};

/* ═══════════════════════════════════════════════════════════════
 * PHẦN B: FRAME ASSEMBLER
 * ═══════════════════════════════════════════════════════════════ */

static void cam_process_payload(struct cam_dev *cam,
                                u8 *data, int len)
{
    struct cam_frame_assembler *asm_ = &cam->assembler;
    struct cam_buffer *buf;
    unsigned long flags;
    u8  hdr_len, flags_byte, fid;
    u8  *payload;
    int  payload_len;
    void *vaddr;

    if (len < 2)
        return;

    hdr_len    = data[0];
    flags_byte = data[1];

    if (hdr_len < 2 || hdr_len > len)
        return;

    /* Bỏ qua packet lỗi */
    if (flags_byte & UVC_STREAM_ERR)
        return;

    fid         = flags_byte & UVC_STREAM_FID;
    payload     = data + hdr_len;
    payload_len = len  - hdr_len;

    /* FID toggle = frame mới → reset assembler */
    if (asm_->in_frame && fid != asm_->fid) {
        dev_dbg(cam->dev, "FID toggle: discarding incomplete frame\n");
        asm_->size     = 0;
        asm_->in_frame = false;
    }

    /* Bắt đầu frame mới — kiểm tra SOI marker */
    if (!asm_->in_frame) {
        if (payload_len < 2 ||
            payload[0] != 0xFF || payload[1] != 0xD8)
            return;

        asm_->fid      = fid;
        asm_->in_frame = true;
        asm_->size     = 0;
    }

    /* Copy payload vào assembler buffer */
    if (payload_len > 0 && asm_->buf) {
        size_t copy = min((size_t)payload_len,
                          asm_->max_size - asm_->size);
        memcpy(asm_->buf + asm_->size, payload, copy);
        asm_->size += copy;
    }

    /* EOF → frame hoàn chỉnh */
    if (flags_byte & UVC_STREAM_EOF) {
        if (asm_->size == 0)
            goto reset;

        /* Lấy buffer từ queue */
        spin_lock_irqsave(&cam->buf_lock, flags);
        if (list_empty(&cam->buf_list)) {
            spin_unlock_irqrestore(&cam->buf_lock, flags);
            goto reset;
        }
        buf = list_first_entry(&cam->buf_list,
                               struct cam_buffer, list);
        list_del(&buf->list);
        spin_unlock_irqrestore(&cam->buf_lock, flags);

        /* Copy assembler → vb2 */
        vaddr = vb2_plane_vaddr(&buf->vb, 0);
        if (vaddr) {
            size_t copy = min(asm_->size,
                              (size_t)cam->fmt.sizeimage);
            memcpy(vaddr, asm_->buf, copy);
            vb2_set_plane_payload(&buf->vb, 0, copy);
        }

        buf->vb.timestamp = ktime_get_ns();
        cam->sequence++;
        vb2_buffer_done(&buf->vb, VB2_BUF_STATE_DONE);

        dev_dbg(cam->dev, "frame %d done (%zu bytes)\n",
                cam->sequence, asm_->size);
reset:
        asm_->size     = 0;
        asm_->in_frame = false;
    }
}

/* ═══════════════════════════════════════════════════════════════
 * PHẦN C: URB MANAGEMENT
 * ═══════════════════════════════════════════════════════════════ */

static void cam_urb_complete(struct urb *urb)
{
    struct cam_urb_ctx *ctx = urb->context;
    struct cam_dev     *cam = ctx->cam;
    int i, ret;

    if (cam->state != CAM_STATE_STREAMING)
        return;

    if (urb->status == 0) {
        for (i = 0; i < urb->number_of_packets; i++) {
            struct usb_iso_packet_descriptor *desc =
                &urb->iso_frame_desc[i];
            if (desc->status == 0 && desc->actual_length > 0)
                cam_process_payload(cam,
                    ctx->transfer_buf + desc->offset,
                    desc->actual_length);
        }
    } else if (urb->status != -ENOENT   &&
               urb->status != -ECONNRESET &&
               urb->status != -ESHUTDOWN) {
        dev_dbg(cam->dev, "URB error: %d\n", urb->status);
    }

    ret = usb_submit_urb(urb, GFP_ATOMIC);
    if (ret && ret != -ENODEV)
        dev_err(cam->dev, "urb resubmit failed: %d\n", ret);
}

static int cam_find_iso_endpoint(struct cam_dev *cam)
{
    struct usb_interface      *intf = cam->intf;
    struct usb_host_interface *altsetting;
    struct usb_endpoint_descriptor *ep;
    int i, j, best_alt = -1, best_pkt = 0;

    for (i = 0; i < intf->num_altsetting; i++) {
        altsetting = &intf->altsetting[i];
        for (j = 0; j < altsetting->desc.bNumEndpoints; j++) {
            ep = &altsetting->endpoint[j].desc;
            if (usb_endpoint_is_isoc_in(ep)) {
                int pkt = usb_endpoint_maxp(ep);
                if (pkt > best_pkt) {
                    best_pkt          = pkt;
                    best_alt          = i;
                    cam->iso_endpoint = ep->bEndpointAddress;
                    cam->pkt_size     = pkt;
                }
            }
        }
    }

    if (best_alt < 0) {
        dev_err(cam->dev, "no ISO endpoint found\n");
        return -ENODEV;
    }

    return usb_set_interface(cam->udev,
             intf->altsetting[0].desc.bInterfaceNumber,
             intf->altsetting[best_alt].desc.bAlternateSetting);
}

static int cam_submit_urbs(struct cam_dev *cam)
{
    int i, j, ret;
    int pkt_size = cam->pkt_size ? cam->pkt_size : CAM_MAX_PKT_SIZE;

    cam->n_urbs = 0;

    for (i = 0; i < CAM_MAX_URBS; i++) {
        struct cam_urb_ctx *ctx = &cam->urbs[i];
        struct urb         *urb;

        urb = usb_alloc_urb(CAM_URB_PACKETS, GFP_KERNEL);
        if (!urb) { ret = -ENOMEM; goto err_free; }
        ctx->urb = urb;
        ctx->cam = cam;

        ctx->transfer_buf = usb_alloc_coherent(cam->udev,
                                pkt_size * CAM_URB_PACKETS,
                                GFP_KERNEL, &ctx->dma);
        if (!ctx->transfer_buf) {
            usb_free_urb(urb);
            ctx->urb = NULL;
            ret = -ENOMEM;
            goto err_free;
        }

        urb->dev                    = cam->udev;
        urb->pipe                   = usb_rcvisocpipe(cam->udev,
                                        cam->iso_endpoint & 0x0f);
        urb->transfer_buffer        = ctx->transfer_buf;
        urb->transfer_dma           = ctx->dma;
        urb->transfer_buffer_length = pkt_size * CAM_URB_PACKETS;
        urb->complete               = cam_urb_complete;
        urb->context                = ctx;
        urb->interval               = 1;
        urb->number_of_packets      = CAM_URB_PACKETS;
        urb->transfer_flags         = URB_ISO_ASAP |
                                      URB_NO_TRANSFER_DMA_MAP;

        for (j = 0; j < CAM_URB_PACKETS; j++) {
            urb->iso_frame_desc[j].offset = j * pkt_size;
            urb->iso_frame_desc[j].length = pkt_size;
        }

        ret = usb_submit_urb(urb, GFP_KERNEL);
        if (ret) {
            dev_err(cam->dev, "submit urb %d failed: %d\n", i, ret);
            goto err_free;
        }
        cam->n_urbs++;
    }
    return 0;

err_free:
    cam_kill_urbs(cam);
    return ret;
}

static void cam_kill_urbs(struct cam_dev *cam)
{
    int i;
    int pkt_size = cam->pkt_size ? cam->pkt_size : CAM_MAX_PKT_SIZE;

    for (i = 0; i < CAM_MAX_URBS; i++) {
        struct cam_urb_ctx *ctx = &cam->urbs[i];
        if (ctx->urb) {
            usb_kill_urb(ctx->urb);
            if (ctx->transfer_buf)
                usb_free_coherent(cam->udev,
                                  pkt_size * CAM_URB_PACKETS,
                                  ctx->transfer_buf, ctx->dma);
            usb_free_urb(ctx->urb);
            ctx->urb          = NULL;
            ctx->transfer_buf = NULL;
        }
    }
    cam->n_urbs = 0;
}

/* ═══════════════════════════════════════════════════════════════
 * PHẦN D: V4L2 IOCTL OPERATIONS
 * ═══════════════════════════════════════════════════════════════ */

static int cam_ioctl_querycap(struct file *file, void *priv,
                              struct v4l2_capability *cap)
{
    struct cam_dev *cam = video_drvdata(file);
    strscpy(cap->driver, DRIVER_NAME,      sizeof(cap->driver));
    strscpy(cap->card,   "DV20 CV Camera", sizeof(cap->card));
    snprintf(cap->bus_info, sizeof(cap->bus_info),
             "usb-%s", dev_name(&cam->udev->dev));
    cap->device_caps  = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
    cap->capabilities = cap->device_caps | V4L2_CAP_DEVICE_CAPS;
    return 0;
}

static int cam_ioctl_enum_fmt(struct file *file, void *priv,
                              struct v4l2_fmtdesc *f)
{
    if (f->index != 0)
        return -EINVAL;
    f->pixelformat = V4L2_PIX_FMT_MJPEG;
    strscpy(f->description, "MJPEG", sizeof(f->description));
    return 0;
}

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
    pix->bytesperline = 0;
    pix->sizeimage    = cam->fmt.sizeimage;
    pix->colorspace   = cam->fmt.colorspace;
    return 0;
}

static int cam_ioctl_s_fmt(struct file *file, void *priv,
                           struct v4l2_format *f)
{
    struct cam_dev        *cam = video_drvdata(file);
    struct v4l2_pix_format *pix = &f->fmt.pix;

    if (f->type != V4L2_BUF_TYPE_VIDEO_CAPTURE)
        return -EINVAL;
    if (vb2_is_busy(&cam->queue))
        return -EBUSY;

    pix->width        = clamp(pix->width,  (u32)320,  (u32)1920);
    pix->height       = clamp(pix->height, (u32)240,  (u32)1080);
    pix->pixelformat  = V4L2_PIX_FMT_MJPEG;
    pix->field        = V4L2_FIELD_NONE;
    pix->colorspace   = V4L2_COLORSPACE_JPEG;
    pix->bytesperline = 0;
    pix->sizeimage    = pix->width * pix->height * 2;

    cam->fmt.width       = pix->width;
    cam->fmt.height      = pix->height;
    cam->fmt.pixelformat = pix->pixelformat;
    cam->fmt.field       = pix->field;
    cam->fmt.colorspace  = pix->colorspace;
    cam->fmt.sizeimage   = pix->sizeimage;

    /* Cập nhật assembler buffer size */
    if (cam->assembler.buf) {
        kfree(cam->assembler.buf);
        cam->assembler.buf      = kmalloc(pix->sizeimage, GFP_KERNEL);
        cam->assembler.max_size = pix->sizeimage;
    }
    return 0;
}

static int cam_ioctl_try_fmt(struct file *file, void *priv,
                             struct v4l2_format *f)
{
    return cam_ioctl_s_fmt(file, priv, f);
}

static int cam_ioctl_enum_input(struct file *file, void *priv,
                                struct v4l2_input *inp)
{
    if (inp->index != 0)
        return -EINVAL;
    inp->type   = V4L2_INPUT_TYPE_CAMERA;
    inp->status = 0;
    strscpy(inp->name, "USB Camera", sizeof(inp->name));
    return 0;
}

static int cam_ioctl_g_input(struct file *file, void *priv,
                             unsigned int *i)
{
    *i = 0;
    return 0;
}

static int cam_ioctl_s_input(struct file *file, void *priv,
                             unsigned int i)
{
    return i == 0 ? 0 : -EINVAL;
}

static int cam_ioctl_g_parm(struct file *file, void *priv,
                            struct v4l2_streamparm *sp)
{
    if (sp->type != V4L2_BUF_TYPE_VIDEO_CAPTURE)
        return -EINVAL;
    sp->parm.capture.timeperframe.numerator   = 1;
    sp->parm.capture.timeperframe.denominator = 30;
    sp->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
    return 0;
}

static const struct v4l2_ioctl_ops cam_ioctl_ops = {
    .vidioc_querycap         = cam_ioctl_querycap,
    .vidioc_enum_fmt_vid_cap = cam_ioctl_enum_fmt,
    .vidioc_g_fmt_vid_cap    = cam_ioctl_g_fmt,
    .vidioc_s_fmt_vid_cap    = cam_ioctl_s_fmt,
    .vidioc_try_fmt_vid_cap  = cam_ioctl_try_fmt,
    .vidioc_enum_input       = cam_ioctl_enum_input,
    .vidioc_g_input          = cam_ioctl_g_input,
    .vidioc_s_input          = cam_ioctl_s_input,
    .vidioc_g_parm           = cam_ioctl_g_parm,
    .vidioc_reqbufs          = vb2_ioctl_reqbufs,
    .vidioc_querybuf         = vb2_ioctl_querybuf,
    .vidioc_qbuf             = vb2_ioctl_qbuf,
    .vidioc_dqbuf            = vb2_ioctl_dqbuf,
    .vidioc_streamon         = vb2_ioctl_streamon,
    .vidioc_streamoff        = vb2_ioctl_streamoff,
    .vidioc_expbuf           = vb2_ioctl_expbuf,
};

/* ═══════════════════════════════════════════════════════════════
 * PHẦN E: FILE OPERATIONS
 * ═══════════════════════════════════════════════════════════════ */

static int cam_fops_open(struct file *file)
{
    return v4l2_fh_open(file);
}

static int cam_fops_release(struct file *file)
{
    vb2_fop_release(file);
    return 0;
}

static const struct v4l2_file_operations cam_fops = {
    .owner          = THIS_MODULE,
    .open           = cam_fops_open,
    .release        = cam_fops_release,
    .poll           = vb2_fop_poll,
    .unlocked_ioctl = video_ioctl2,
    .mmap           = vb2_fop_mmap,
    .read           = vb2_fop_read,
};

/* ═══════════════════════════════════════════════════════════════
 * PHẦN F: VB2 QUEUE INIT
 * ═══════════════════════════════════════════════════════════════ */

static int cam_queue_init(struct cam_dev *cam)
{
    struct vb2_queue *q = &cam->queue;

    q->type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    q->io_modes           = VB2_MMAP | VB2_USERPTR | VB2_READ;
    q->dev                = cam->dev;
    q->drv_priv           = cam;
    q->buf_struct_size    = sizeof(struct cam_buffer);
    q->ops                = &cam_vb2_ops;
    q->mem_ops            = &vb2_vmalloc_memops;
    q->timestamp_flags    = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
    q->min_queued_buffers = CAM_MIN_BUFFERS;
    q->lock               = &cam->lock;

    return vb2_queue_init(q);
}

/* ═══════════════════════════════════════════════════════════════
 * PHẦN G: USB PROBE / DISCONNECT
 * ═══════════════════════════════════════════════════════════════ */

static int cam_usb_probe(struct usb_interface *intf,
                         const struct usb_device_id *id)
{
    struct usb_device *udev = interface_to_usbdev(intf);
    struct cam_dev    *cam;
    int ret;

    if (intf->altsetting[0].desc.bInterfaceSubClass != 2) {
        dev_info(&intf->dev, "skipping non-streaming interface\n");
        return -ENODEV;
    }

    cam = kzalloc(sizeof(*cam), GFP_KERNEL);
    if (!cam)
        return -ENOMEM;

    cam->udev  = udev;
    cam->intf  = intf;
    cam->dev   = &intf->dev;
    cam->index = 0;
    g_cam      = cam;
    usb_set_intfdata(intf, cam);

    mutex_init(&cam->lock);
    spin_lock_init(&cam->buf_lock);
    INIT_LIST_HEAD(&cam->buf_list);

    /* Format mặc định */
    cam->fmt.width       = CAM_DEFAULT_WIDTH;
    cam->fmt.height      = CAM_DEFAULT_HEIGHT;
    cam->fmt.pixelformat = V4L2_PIX_FMT_MJPEG;
    cam->fmt.field       = V4L2_FIELD_NONE;
    cam->fmt.colorspace  = V4L2_COLORSPACE_JPEG;
    cam->fmt.sizeimage   = CAM_DEFAULT_WIDTH * CAM_DEFAULT_HEIGHT * 2;
    cam->state           = CAM_STATE_IDLE;

    /* Cấp phát assembler buffer */
    cam->assembler.buf = kmalloc(cam->fmt.sizeimage, GFP_KERNEL);
    if (!cam->assembler.buf) {
        ret = -ENOMEM;
        goto err_free;
    }
    cam->assembler.max_size = cam->fmt.sizeimage;
    cam->assembler.in_frame = false;
    cam->assembler.size     = 0;

    ret = cam_find_iso_endpoint(cam);
    if (ret) goto err_assembler;

    ret = v4l2_device_register(cam->dev, &cam->v4l2_dev);
    if (ret) goto err_assembler;

    ret = cam_queue_init(cam);
    if (ret) goto err_v4l2;

    cam->vdev.v4l2_dev    = &cam->v4l2_dev;
    cam->vdev.fops        = &cam_fops;
    cam->vdev.ioctl_ops   = &cam_ioctl_ops;
    cam->vdev.release     = video_device_release_empty;
    cam->vdev.queue       = &cam->queue;
    cam->vdev.lock        = &cam->lock;
    cam->vdev.device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
    strscpy(cam->vdev.name, "DV20 CV Camera", sizeof(cam->vdev.name));
    video_set_drvdata(&cam->vdev, cam);

    ret = video_register_device(&cam->vdev, VFL_TYPE_VIDEO, -1);
    if (ret) goto err_v4l2;

    dev_info(cam->dev,
             "[%s] v2.1 probed: /dev/%s (ep=0x%02x pkt=%d)\n",
             DRIVER_NAME,
             video_device_node_name(&cam->vdev),
             cam->iso_endpoint, cam->pkt_size);

    usb_get_dev(udev);
    return 0;

err_v4l2:
    v4l2_device_unregister(&cam->v4l2_dev);
err_assembler:
    kfree(cam->assembler.buf);
err_free:
    kfree(cam);
    return ret;
}

static void cam_usb_disconnect(struct usb_interface *intf)
{
    struct cam_dev *cam = usb_get_intfdata(intf);

    if (!cam)
        return;

    cam->state = CAM_STATE_ERROR;
    cam_kill_urbs(cam);
    video_unregister_device(&cam->vdev);
    v4l2_device_unregister(&cam->v4l2_dev);
    kfree(cam->assembler.buf);
    usb_put_dev(cam->udev);
    kfree(cam);

    dev_info(&intf->dev, "[%s] disconnected\n", DRIVER_NAME);
}

/* ═══════════════════════════════════════════════════════════════
 * PHẦN H: USB DRIVER + MODULE INIT
 * ═══════════════════════════════════════════════════════════════ */

static struct usb_driver cam_usb_driver = {
    .name       = DRIVER_NAME,
    .probe      = cam_usb_probe,
    .disconnect = cam_usb_disconnect,
    .id_table   = cam_usb_id_table,
};

static int __init cam_module_init(void)
{
    int ret;
    pr_info("[%s] loading v2.1\n", DRIVER_NAME);

    ret = usb_register(&cam_usb_driver);
    if (ret) {
        pr_err("[%s] usb_register failed: %d\n", DRIVER_NAME, ret);
        return ret;
    }

    pr_info("[%s] loaded\n", DRIVER_NAME);
    return 0;
}

static void __exit cam_module_exit(void)
{
    usb_deregister(&cam_usb_driver);
    pr_info("[%s] unloaded\n", DRIVER_NAME);
}

module_init(cam_module_init);
module_exit(cam_module_exit);