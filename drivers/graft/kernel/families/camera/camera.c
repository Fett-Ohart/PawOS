// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     Linux's cameras (V4L2) as PawOS's camera door wants them
 *
 * A Linux program opens /dev/video0 and talks to it with ioctls. This file is that program: it opens the same
 * way, through Linux's own v4l2-dev.c, asks the driver the same questions, and passes every picture on.
 */
#include <linux/cdev.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/usb.h>
#include <linux/videodev2.h>
#include <media/v4l2-device.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-v4l2.h>
#include <graft/host_camera.h>

#define VIDEO_NUM_DEVICES 256 /* as in v4l2-dev.c */
#define PICTURES 4

struct usb_device *graft_usb_gadget(void *dev);

/* ---- /dev/videoN: where Linux keeps device files ---- */

static struct cdev *nodes[VIDEO_NUM_DEVICES];
static DEFINE_MUTEX(node_lock);

struct cdev *cdev_alloc(void) { return kzalloc(sizeof(struct cdev), GFP_KERNEL); }
int cdev_add(struct cdev *c, dev_t dev, unsigned int count)
{
	if (MINOR(dev) >= VIDEO_NUM_DEVICES) return -EINVAL;
	c->dev = dev;
	mutex_lock(&node_lock);
	nodes[MINOR(dev)] = c;
	mutex_unlock(&node_lock);
	return 0;
}
void cdev_del(struct cdev *c)
{
	mutex_lock(&node_lock);
	if (nodes[MINOR(c->dev)] == c) nodes[MINOR(c->dev)] = NULL;
	mutex_unlock(&node_lock);
	kfree(c); /* whoever has it open holds the video device, not this */
}
int register_chrdev_region(dev_t from, unsigned int count, const char *name) { return 0; }
void unregister_chrdev_region(dev_t from, unsigned int count) { }

struct open_file { /* one program that has it open */
	struct file file;
	struct inode inode;
	const struct file_operations *ops;
	struct video_device *v;
};
static struct open_file *open_node(int minor)
{
	struct open_file *o = kzalloc(sizeof(*o), GFP_KERNEL);
	int err = -ENODEV;
	if (!o) return ERR_PTR(-ENOMEM);
	o->inode.i_rdev = MKDEV(VIDEO_MAJOR, minor);
	o->file.f_inode = &o->inode;
	o->file.f_mode = FMODE_READ | FMODE_WRITE;
	mutex_lock(&node_lock);
	if (nodes[minor]) o->ops = nodes[minor]->ops;
	mutex_unlock(&node_lock);
	if (o->ops) err = o->ops->open(&o->inode, &o->file);
	if (err) { kfree(o); return ERR_PTR(err); }
	o->v = video_devdata(&o->file);
	return o;
}
static void close_node(struct open_file *o)
{
	o->ops->release(&o->inode, &o->file);
	kfree(o);
}
static int ask(struct open_file *o, unsigned int cmd, void *arg) { return o->ops->unlocked_ioctl(&o->file, cmd, (unsigned long)arg); }

/* ---- v4l2-ioctl.c copies questions from a program's memory, checks them and calls the driver. Ours come from right here ---- */

unsigned int v4l2_translate_cmd(unsigned int cmd) { return cmd; }
const char *v4l2_type_names[] = {
	[0] = "0", [V4L2_BUF_TYPE_VIDEO_CAPTURE] = "vid-cap", [V4L2_BUF_TYPE_VIDEO_OUTPUT] = "vid-out", [V4L2_BUF_TYPE_META_CAPTURE] = "meta-cap",
	[V4L2_BUF_TYPE_META_OUTPUT] = "meta-out" };

long video_ioctl2(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct video_device *v = video_devdata(f);
	const struct v4l2_ioctl_ops *ops = v->ioctl_ops;
	void *p = (void *)arg, *fh = f->private_data;
	long ret = -ENOTTY;

	if (v->lock && mutex_lock_interruptible(v->lock)) return -ERESTARTSYS;
	if (!video_is_registered(v)) ret = -ENODEV;
#define ASK(word, call) else if (cmd == word) { if (ops->call) ret = ops->call(f, fh, p); }
	ASK(VIDIOC_ENUM_FMT, vidioc_enum_fmt_vid_cap)
	ASK(VIDIOC_ENUM_FRAMESIZES, vidioc_enum_framesizes)
	ASK(VIDIOC_ENUM_FRAMEINTERVALS, vidioc_enum_frameintervals)
	ASK(VIDIOC_QUERYCAP, vidioc_querycap)
	ASK(VIDIOC_G_FMT, vidioc_g_fmt_vid_cap)
	ASK(VIDIOC_S_FMT, vidioc_s_fmt_vid_cap)
	ASK(VIDIOC_S_PARM, vidioc_s_parm)
	ASK(VIDIOC_REQBUFS, vidioc_reqbufs)
	ASK(VIDIOC_QBUF, vidioc_qbuf)
	ASK(VIDIOC_DQBUF, vidioc_dqbuf)
	ASK(VIDIOC_QUERY_EXT_CTRL, vidioc_query_ext_ctrl)
	ASK(VIDIOC_QUERYMENU, vidioc_querymenu)
	ASK(VIDIOC_G_EXT_CTRLS, vidioc_g_ext_ctrls)
	ASK(VIDIOC_S_EXT_CTRLS, vidioc_s_ext_ctrls)
	else if (cmd == VIDIOC_STREAMON && ops->vidioc_streamon) ret = ops->vidioc_streamon(f, fh, *(int *)p);
	else if (cmd == VIDIOC_STREAMOFF && ops->vidioc_streamoff) ret = ops->vidioc_streamoff(f, fh, *(int *)p);
	if (v->lock) mutex_unlock(v->lock);
	return ret;
}

/* ---- The camera ---- */

struct cam {
	int minor;
	struct open_file *o; /* while it's on */
	struct task_struct *pump;
	void *door;
};
struct size { u32 linux_fourcc, width, height; };

/* What the libraries in the program can read (sdk/lib/pawcam) */
static const struct { u32 in, out; int bits; } known[] = {
	{ V4L2_PIX_FMT_YUYV, v4l2_fourcc('Y', 'U', 'Y', '2'), 16 },
	{ V4L2_PIX_FMT_UYVY, v4l2_fourcc('U', 'Y', 'V', 'Y'), 16 },
	{ V4L2_PIX_FMT_NV12, v4l2_fourcc('N', 'V', '1', '2'), 12 },
	{ V4L2_PIX_FMT_MJPEG, v4l2_fourcc('M', 'J', 'P', 'G'), 0 },
	{ V4L2_PIX_FMT_JPEG, v4l2_fourcc('M', 'J', 'P', 'G'), 0 },
};

static u32 units(const struct v4l2_fract *f) { return f->denominator ? div_u64((u64)f->numerator * 10000000, f->denominator) : 0; }

static int nth_format(struct open_file *o, int index, struct host_cam_format *f, struct size *s)
{
	struct v4l2_fmtdesc d;
	struct v4l2_frmsizeenum z;
	struct v4l2_frmivalenum t;
	int i, k, n, seen = 0;

	for (i = 0; ; i++) {
		memset(&d, 0, sizeof(d));
		d.index = i;
		d.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		if (ask(o, VIDIOC_ENUM_FMT, &d)) return -ENOENT;
		for (k = 0; k < ARRAY_SIZE(known) && known[k].in != d.pixelformat; k++) ;
		if (k == ARRAY_SIZE(known)) continue;
		for (n = 0; ; n++) {
			memset(&z, 0, sizeof(z));
			z.index = n;
			z.pixel_format = d.pixelformat;
			if (ask(o, VIDIOC_ENUM_FRAMESIZES, &z) || z.type != V4L2_FRMSIZE_TYPE_DISCRETE) break;
			if (seen++ == index) goto found;
		}
	}
found:
	*s = (struct size) { d.pixelformat, z.discrete.width, z.discrete.height };
	memset(f, 0, sizeof(*f));
	f->fourcc = known[k].out;
	f->bits = known[k].bits;
	f->width = s->width;
	f->height = s->height;
	f->size = f->width * f->height * (f->bits ?: 16) / 8;
	for (n = 0; n < ARRAY_SIZE(f->interval); n++) {
		memset(&t, 0, sizeof(t));
		t.index = n;
		t.pixel_format = d.pixelformat;
		t.width = s->width;
		t.height = s->height;
		if (ask(o, VIDIOC_ENUM_FRAMEINTERVALS, &t)) break;
		if (t.type != V4L2_FRMIVAL_TYPE_DISCRETE) {
			f->interval[0] = units(&t.stepwise.min);
			f->interval[1] = units(&t.stepwise.max);
			f->interval[2] = units(&t.stepwise.step);
			f->interval_default = f->interval[0];
			return 0;
		}
		f->interval[n] = units(&t.discrete);
		if (!n || f->interval[n] < f->interval_default) f->interval_default = f->interval[n];
	}
	f->intervals = n;
	if (!n) { f->intervals = 1; f->interval[0] = f->interval_default = 333333; }
	return 0;
}

BORDER void *kpi_cam_find(void *dev, char *name, int length, h_u16 *vendor, h_u16 *product)
{
	struct usb_device *gadget = graft_usb_gadget(dev);
	struct cam *c;
	int i;

	for (i = 0; gadget && i < VIDEO_NUM_DEVICES; i++) {
		struct open_file *o = open_node(i);
		struct host_cam_format f;
		struct size s;
		struct device *d;
		bool ours = false;

		if (IS_ERR(o)) continue;
		for (d = o->v->dev_parent; d && !ours; d = d->parent) ours = d == &gadget->dev;
		/* some have a second node that only tells when each picture was taken */
		if (ours) ours = (o->v->device_caps & V4L2_CAP_VIDEO_CAPTURE) && !nth_format(o, 0, &f, &s);
		if (ours) strscpy(name, gadget->product && gadget->product[0] ? gadget->product : o->v->name, length);
		close_node(o);
		if (!ours) continue;
		*vendor = le16_to_cpu(gadget->descriptor.idVendor);
		*product = le16_to_cpu(gadget->descriptor.idProduct);
		c = kzalloc(sizeof(*c), GFP_KERNEL);
		if (c) c->minor = i;
		return c;
	}
	return NULL;
}
BORDER void kpi_cam_forget(void *cam) { kfree(cam); }

BORDER int kpi_cam_format(void *cam, int index, struct host_cam_format *f)
{
	struct cam *c = cam;
	struct open_file *o = open_node(c->minor);
	struct size s;
	int err;
	if (IS_ERR(o)) return PTR_ERR(o);
	err = nth_format(o, index, f, &s);
	close_node(o);
	return err;
}

static int give(struct open_file *o, int index) /* an empty buffer to the driver */
{
	struct v4l2_buffer b = { .index = index, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	return ask(o, VIDIOC_QBUF, &b);
}
static int pump(void *arg)
{
	struct cam *c = arg;
	while (!kthread_should_stop()) {
		struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
		int err = ask(c->o, VIDIOC_DQBUF, &b); /* waits for a picture, or for the end */
		if (err) { msleep(10); continue; }
		if (b.flags & V4L2_BUF_FLAG_ERROR) { host_cam_picture(c->door, NULL, 0); msleep(1); }
		else host_cam_picture(c->door, vb2_plane_vaddr(vb2_get_buffer(c->o->v->queue, b.index), 0), b.bytesused);
		if (give(c->o, b.index)) msleep(10);
	}
	return 0;
}

/* Works for a camera that is gone already, too: then the ioctl refuses, but the queue is still ours */
static void stop(struct cam *c)
{
	struct vb2_queue *q = c->o->v->queue;
	mutex_lock(q->lock);
	vb2_streamoff(q, V4L2_BUF_TYPE_VIDEO_CAPTURE);
	mutex_unlock(q->lock);
	if (c->pump) kthread_stop(c->pump);
	c->pump = NULL;
	close_node(c->o);
	c->o = NULL;
}

BORDER int kpi_cam_start(void *cam, int format, h_u32 *interval, void *door)
{
	struct cam *c = cam;
	struct host_cam_format f;
	struct size s;
	struct v4l2_format want = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	struct v4l2_streamparm speed = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
	struct v4l2_requestbuffers room = { .count = PICTURES, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_MMAP };
	int err, i, type = V4L2_BUF_TYPE_VIDEO_CAPTURE;

	c->o = open_node(c->minor);
	if (IS_ERR(c->o)) { err = PTR_ERR(c->o); c->o = NULL; return err; }
	err = nth_format(c->o, format, &f, &s);
	if (err) goto bad;
	want.fmt.pix.pixelformat = s.linux_fourcc;
	want.fmt.pix.width = s.width;
	want.fmt.pix.height = s.height;
	want.fmt.pix.field = V4L2_FIELD_ANY;
	err = ask(c->o, VIDIOC_S_FMT, &want);
	if (!err && (want.fmt.pix.width != s.width || want.fmt.pix.height != s.height || want.fmt.pix.pixelformat != s.linux_fourcc)) err = -EINVAL;
	if (err) goto bad;

	speed.parm.capture.timeperframe.numerator = *interval;
	speed.parm.capture.timeperframe.denominator = 10000000;
	if (!ask(c->o, VIDIOC_S_PARM, &speed) && units(&speed.parm.capture.timeperframe)) *interval = units(&speed.parm.capture.timeperframe);

	err = ask(c->o, VIDIOC_REQBUFS, &room);
	if (err) goto bad;
	for (i = 0; i < room.count && !err; i++) err = give(c->o, i);
	c->door = door;
	if (!err) err = ask(c->o, VIDIOC_STREAMON, &type);
	if (err) goto bad;
	c->pump = kthread_run(pump, c, "camera");
	if (!IS_ERR(c->pump)) return 0;
	err = PTR_ERR(c->pump);
	c->pump = NULL;
	stop(c);
	return err;
bad:
	pr_err("camera: %ux%u refused: %d\n", s.width, s.height, err);
	close_node(c->o);
	c->o = NULL;
	return err;
}
BORDER void kpi_cam_stop(void *cam) { if (((struct cam *)cam)->o) stop(cam); }

/* ---- Brightness and the like ---- */

static const struct { h_u32 property, id, self; } controls[] = { /* self: the switch for "by itself" */
	{ 0, V4L2_CID_BRIGHTNESS }, { 1, V4L2_CID_CONTRAST }, { 2, V4L2_CID_HUE, V4L2_CID_HUE_AUTO }, { 3, V4L2_CID_SATURATION },
	{ 4, V4L2_CID_SHARPNESS }, { 5, V4L2_CID_GAMMA }, { 7, V4L2_CID_WHITE_BALANCE_TEMPERATURE, V4L2_CID_AUTO_WHITE_BALANCE },
	{ 8, V4L2_CID_BACKLIGHT_COMPENSATION }, { 9, V4L2_CID_GAIN }, { 13, V4L2_CID_POWER_LINE_FREQUENCY },
	{ 0x103, V4L2_CID_ZOOM_ABSOLUTE }, { 0x104, V4L2_CID_EXPOSURE_ABSOLUTE, V4L2_CID_EXPOSURE_AUTO }, { 0x106, V4L2_CID_FOCUS_ABSOLUTE, V4L2_CID_FOCUS_AUTO },
};
static int one(struct open_file *o, unsigned int cmd, u32 id, int *value)
{
	struct v4l2_ext_control x = { .id = id, .value = *value };
	struct v4l2_ext_controls xs = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &x };
	int err = ask(o, cmd, &xs);
	*value = x.value;
	return err;
}
static bool has(struct open_file *o, u32 id, struct v4l2_query_ext_ctrl *q)
{
	memset(q, 0, sizeof(*q));
	q->id = id;
	return id && !ask(o, VIDIOC_QUERY_EXT_CTRL, q) && !(q->flags & V4L2_CTRL_FLAG_DISABLED);
}
static int control_of(h_u32 property)
{
	int i;
	for (i = 0; i < ARRAY_SIZE(controls); i++) if (controls[i].property == property) return i;
	return -1;
}

BORDER int kpi_cam_get(void *cam, struct host_cam_property *p)
{
	struct open_file *o;
	struct v4l2_query_ext_ctrl q, self;
	int i = control_of(p->property), on = 0, err = -ENOENT;

	if (i < 0) return -ENOENT;
	o = open_node(((struct cam *)cam)->minor);
	if (IS_ERR(o)) return PTR_ERR(o);
	if (has(o, controls[i].id, &q) && !(err = one(o, VIDIOC_G_EXT_CTRLS, controls[i].id, &p->value))) {
		p->minimum = q.minimum;
		p->maximum = q.maximum;
		p->step = q.step ?: 1;
		p->normal = q.default_value;
		p->flags = p->can = 2;
		if (has(o, controls[i].self, &self) && !one(o, VIDIOC_G_EXT_CTRLS, controls[i].self, &on)) {
			p->can = 3;
			if (controls[i].self == V4L2_CID_EXPOSURE_AUTO ? on != V4L2_EXPOSURE_MANUAL : on) p->flags = 1;
		}
	}
	close_node(o);
	return err;
}

BORDER int kpi_cam_set(void *cam, const struct host_cam_property *p)
{
	struct open_file *o;
	struct v4l2_query_ext_ctrl q;
	int i = control_of(p->property), err = 0, value = p->value, on = p->flags == 1;

	if (i < 0) return -ENOENT;
	o = open_node(((struct cam *)cam)->minor);
	if (IS_ERR(o)) return PTR_ERR(o);
	if (has(o, controls[i].self, &q)) {
		if (controls[i].self == V4L2_CID_EXPOSURE_AUTO) {
			int way = on ? V4L2_EXPOSURE_APERTURE_PRIORITY : V4L2_EXPOSURE_MANUAL;
			err = one(o, VIDIOC_S_EXT_CTRLS, controls[i].self, &way);
			way = V4L2_EXPOSURE_AUTO;
			if (err && on) err = one(o, VIDIOC_S_EXT_CTRLS, controls[i].self, &way);
		}
		else err = one(o, VIDIOC_S_EXT_CTRLS, controls[i].self, &on);
	}
	else if (p->flags == 1) err = -EINVAL;
	if (!err && p->flags != 1) err = one(o, VIDIOC_S_EXT_CTRLS, controls[i].id, &value);
	close_node(o);
	return err;
}
