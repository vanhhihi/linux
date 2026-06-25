#include <linux/module.h>
#include <linux/export-internal.h>
#include <linux/compiler.h>

MODULE_INFO(name, KBUILD_MODNAME);

__visible struct module __this_module
__section(".gnu.linkonce.this_module") = {
	.name = KBUILD_MODNAME,
	.init = init_module,
#ifdef CONFIG_MODULE_UNLOAD
	.exit = cleanup_module,
#endif
	.arch = MODULE_ARCH_INIT,
};



static const struct modversion_info ____versions[]
__used __section("__versions") = {
	{ 0x7a7304c6, "vb2_buffer_done" },
	{ 0x40a621c5, "snprintf" },
	{ 0xa8f96c6e, "usb_deregister" },
	{ 0xc5823ea1, "vb2_plane_vaddr" },
	{ 0xa53f4e29, "memcpy" },
	{ 0x97acb853, "ktime_get" },
	{ 0x8c18c8e2, "usb_submit_urb" },
	{ 0xbe011736, "__dynamic_dev_dbg" },
	{ 0xe4de56b4, "__ubsan_handle_load_invalid_value" },
	{ 0xbd03ed67, "random_kmalloc_seed" },
	{ 0xfaabfe5e, "kmalloc_caches" },
	{ 0xc064623f, "__kmalloc_cache_noprof" },
	{ 0xc1e6c71e, "__mutex_init" },
	{ 0xea7b2a90, "usb_driver_claim_interface" },
	{ 0x385e7f25, "v4l2_device_register" },
	{ 0xd0dc4385, "vb2_vmalloc_memops" },
	{ 0x31c0f9b0, "vb2_queue_init" },
	{ 0xefea9c9e, "video_device_release_empty" },
	{ 0x2644068d, "__video_register_device" },
	{ 0x37602407, "usb_get_dev" },
	{ 0xbd03ed67, "__ref_stack_chk_guard" },
	{ 0xf46d5bf3, "mutex_unlock" },
	{ 0xf76bbc40, "usb_autopm_get_interface" },
	{ 0x6c00f410, "usb_control_msg" },
	{ 0x208da9f5, "usb_autopm_put_interface" },
	{ 0xf46d5bf3, "mutex_lock" },
	{ 0x3fdc3369, "usb_alloc_urb" },
	{ 0x37688b23, "usb_alloc_coherent" },
	{ 0xd272d446, "__stack_chk_fail" },
	{ 0xa2634152, "vb2_fop_read" },
	{ 0xa59ab014, "vb2_fop_poll" },
	{ 0x08552149, "video_ioctl2" },
	{ 0x2eca2015, "vb2_fop_mmap" },
	{ 0x4d023d2b, "vb2_ioctl_reqbufs" },
	{ 0xdda4665c, "vb2_ioctl_querybuf" },
	{ 0xdda4665c, "vb2_ioctl_qbuf" },
	{ 0x540509f0, "vb2_ioctl_expbuf" },
	{ 0xdda4665c, "vb2_ioctl_dqbuf" },
	{ 0x59700c43, "vb2_ioctl_streamon" },
	{ 0x59700c43, "vb2_ioctl_streamoff" },
	{ 0x99f38a35, "vb2_ops_wait_prepare" },
	{ 0x99f38a35, "vb2_ops_wait_finish" },
	{ 0xd272d446, "__fentry__" },
	{ 0xd272d446, "__x86_return_thunk" },
	{ 0xe1e1f979, "_raw_spin_lock_irqsave" },
	{ 0x81a1a811, "_raw_spin_unlock_irqrestore" },
	{ 0xe8213e80, "_printk" },
	{ 0xadb55ac9, "usb_register_driver" },
	{ 0x0c8e9a2d, "usb_kill_urb" },
	{ 0xc3f320b4, "usb_free_coherent" },
	{ 0x0c8e9a2d, "usb_free_urb" },
	{ 0x90a48d82, "__ubsan_handle_out_of_bounds" },
	{ 0xefea9c9e, "video_unregister_device" },
	{ 0x8400cfbf, "v4l2_device_unregister" },
	{ 0x01f01dad, "usb_driver_release_interface" },
	{ 0xa31fd687, "usb_put_dev" },
	{ 0xcb8b6ec6, "kfree" },
	{ 0x9b1de7cb, "_dev_info" },
	{ 0x9b1de7cb, "_dev_err" },
	{ 0xa1a295d0, "video_devdata" },
	{ 0x5501f767, "vb2_fop_release" },
	{ 0x2c90d796, "v4l2_fh_open" },
	{ 0xc98698bb, "usb_set_interface" },
	{ 0xbebe66ff, "module_layout" },
};

static const u32 ____version_ext_crcs[]
__used __section("__version_ext_crcs") = {
	0x7a7304c6,
	0x40a621c5,
	0xa8f96c6e,
	0xc5823ea1,
	0xa53f4e29,
	0x97acb853,
	0x8c18c8e2,
	0xbe011736,
	0xe4de56b4,
	0xbd03ed67,
	0xfaabfe5e,
	0xc064623f,
	0xc1e6c71e,
	0xea7b2a90,
	0x385e7f25,
	0xd0dc4385,
	0x31c0f9b0,
	0xefea9c9e,
	0x2644068d,
	0x37602407,
	0xbd03ed67,
	0xf46d5bf3,
	0xf76bbc40,
	0x6c00f410,
	0x208da9f5,
	0xf46d5bf3,
	0x3fdc3369,
	0x37688b23,
	0xd272d446,
	0xa2634152,
	0xa59ab014,
	0x08552149,
	0x2eca2015,
	0x4d023d2b,
	0xdda4665c,
	0xdda4665c,
	0x540509f0,
	0xdda4665c,
	0x59700c43,
	0x59700c43,
	0x99f38a35,
	0x99f38a35,
	0xd272d446,
	0xd272d446,
	0xe1e1f979,
	0x81a1a811,
	0xe8213e80,
	0xadb55ac9,
	0x0c8e9a2d,
	0xc3f320b4,
	0x0c8e9a2d,
	0x90a48d82,
	0xefea9c9e,
	0x8400cfbf,
	0x01f01dad,
	0xa31fd687,
	0xcb8b6ec6,
	0x9b1de7cb,
	0x9b1de7cb,
	0xa1a295d0,
	0x5501f767,
	0x2c90d796,
	0xc98698bb,
	0xbebe66ff,
};
static const char ____version_ext_names[]
__used __section("__version_ext_names") =
	"vb2_buffer_done\0"
	"snprintf\0"
	"usb_deregister\0"
	"vb2_plane_vaddr\0"
	"memcpy\0"
	"ktime_get\0"
	"usb_submit_urb\0"
	"__dynamic_dev_dbg\0"
	"__ubsan_handle_load_invalid_value\0"
	"random_kmalloc_seed\0"
	"kmalloc_caches\0"
	"__kmalloc_cache_noprof\0"
	"__mutex_init\0"
	"usb_driver_claim_interface\0"
	"v4l2_device_register\0"
	"vb2_vmalloc_memops\0"
	"vb2_queue_init\0"
	"video_device_release_empty\0"
	"__video_register_device\0"
	"usb_get_dev\0"
	"__ref_stack_chk_guard\0"
	"mutex_unlock\0"
	"usb_autopm_get_interface\0"
	"usb_control_msg\0"
	"usb_autopm_put_interface\0"
	"mutex_lock\0"
	"usb_alloc_urb\0"
	"usb_alloc_coherent\0"
	"__stack_chk_fail\0"
	"vb2_fop_read\0"
	"vb2_fop_poll\0"
	"video_ioctl2\0"
	"vb2_fop_mmap\0"
	"vb2_ioctl_reqbufs\0"
	"vb2_ioctl_querybuf\0"
	"vb2_ioctl_qbuf\0"
	"vb2_ioctl_expbuf\0"
	"vb2_ioctl_dqbuf\0"
	"vb2_ioctl_streamon\0"
	"vb2_ioctl_streamoff\0"
	"vb2_ops_wait_prepare\0"
	"vb2_ops_wait_finish\0"
	"__fentry__\0"
	"__x86_return_thunk\0"
	"_raw_spin_lock_irqsave\0"
	"_raw_spin_unlock_irqrestore\0"
	"_printk\0"
	"usb_register_driver\0"
	"usb_kill_urb\0"
	"usb_free_coherent\0"
	"usb_free_urb\0"
	"__ubsan_handle_out_of_bounds\0"
	"video_unregister_device\0"
	"v4l2_device_unregister\0"
	"usb_driver_release_interface\0"
	"usb_put_dev\0"
	"kfree\0"
	"_dev_info\0"
	"_dev_err\0"
	"video_devdata\0"
	"vb2_fop_release\0"
	"v4l2_fh_open\0"
	"usb_set_interface\0"
	"module_layout\0"
;

MODULE_INFO(depends, "videobuf2-common,videodev,videobuf2-vmalloc,videobuf2-v4l2");

MODULE_ALIAS("usb:v5986p212Bd*dc*dsc*dp*ic*isc*ip*in*");
MODULE_ALIAS("usb:v4C4Ap4A55d*dc*dsc*dp*ic*isc*ip*in*");
MODULE_ALIAS("usb:v1BCFp0D1Ad*dc*dsc*dp*ic*isc*ip*in*");

MODULE_INFO(srcversion, "4C4397DBE9716DEE39A4C39");
