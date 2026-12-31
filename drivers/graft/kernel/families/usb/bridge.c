// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     A USB controller that Linux believes in, with PawOS's own USB stack behind it
 *
 * Linux's whole USB core (drivers/usb/core) runs unchanged above this. Each gadget PawOS gives us sits in a port of
 * its own. PawOS has already given it an address, so the few requests that a real controller or PawOS must handle
 * itself (address, configuration, setting, halt, reset) are answered or translated here, everything else travels on.
 * The idea is the one of Linux's own usbip/vhci_hcd.c, the code is ours.
 */
#include <linux/usb.h>
#include <linux/usb/hcd.h>
#include <linux/usb/ch11.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <linux/delay.h>
#include <graft/host_usb.h>

#define PORTS 8

struct seat { /* a port and the gadget in it */
	void *host;
	int speed;
	u32 status;          /* as a hub tells it: low half the state, high half what changed */
	bool taken, gone, up; /* up: PawOS has a configuration running */
	struct work_struct reset;
	struct hub *hub;
};
struct hub { /* one for USB 1 and 2, one for USB 3, as in Linux */
	struct seat seat[PORTS];
};
struct job { /* one urb under way */
	struct host_usb_transfer t;
	struct urb *urb;
	struct seat *s;
	struct work_struct work;
	struct list_head ending;
	refcount_t ref;      /* one for the urb, one for each call into PawOS that may still look at t */
	bool sent, stop, done, tail;
	struct delayed_work later;
	int result;
	u32 moved;
};

static DEFINE_SPINLOCK(lock); /* seats, jobs and Linux's list of urbs per endpoint */
static DEFINE_MUTEX(making);
static struct usb_hcd *hubs[2];
static struct platform_device *box;
/* The hub prints the name of the controller's driver, so there has to be one */
static struct device_driver box_driver = { .name = "pawusb" };

static struct hub *hub_of(struct usb_hcd *hcd) { return (struct hub *)hcd->hcd_priv; }
static struct usb_hcd *hcd_of(struct hub *h) { return container_of((void *)h, struct usb_hcd, hcd_priv); }
static bool super(struct usb_hcd *hcd) { return hcd->speed >= HCD_USB3; }

/* ---- Transfers ---- */

static int linux_error(int status)
{
	switch (status) {
	case HOST_USB_OK: return 0;
	case HOST_USB_CANCELED: return -ENOENT;
	case HOST_USB_STALL: return -EPIPE;
	case HOST_USB_GONE: return -ESHUTDOWN;
	case HOST_USB_BABBLE: return -EOVERFLOW;
	case HOST_USB_NOT_RUN: return -EXDEV;
	case HOST_USB_NO_MEMORY: return -ENOMEM;
	case HOST_USB_REFUSED: return -EINVAL;
	default: return -EPROTO;
	}
}

static void put_job(struct job *j)
{
	if (!refcount_dec_and_test(&j->ref)) return;
	kfree(j->t.packet);
	kfree(j);
}
static void finish(struct job *j) /* the urb goes back to its driver */
{
	struct urb *urb = j->urb;
	struct usb_hcd *hcd = bus_to_hcd(urb->dev->bus);
	unsigned long flags;
	int i, err = j->result;

	if (usb_pipeisoc(urb->pipe) && j->t.packet) {
		urb->error_count = 0;
		for (i = 0; i < urb->number_of_packets; i++) {
			urb->iso_frame_desc[i].actual_length = j->t.packet[i].actual;
			urb->iso_frame_desc[i].status = err ? err : linux_error(j->t.packet[i].status);
			if (urb->iso_frame_desc[i].status) urb->error_count++;
		}
	}
	urb->actual_length = j->moved;
	if (!err && (urb->transfer_flags & URB_SHORT_NOT_OK) && j->moved < urb->transfer_buffer_length) err = -EREMOTEIO;

	spin_lock_irqsave(&lock, flags);
	usb_hcd_unlink_urb_from_ep(hcd, urb);
	urb->hcpriv = NULL;
	spin_unlock_irqrestore(&lock, flags);
	put_job(j);
	local_irq_save(flags);
	usb_hcd_giveback_urb(hcd, urb, err);
	local_irq_restore(flags);
}

/* Whoever hands in an urb may hold the lock that the urb's own end takes (usbnet does), so nothing ends while it is being handed in */
static LIST_HEAD(ending);
static void end_them(struct tasklet_struct *t)
{
	unsigned long flags;
	struct job *j;

	for (;;) {
		spin_lock_irqsave(&lock, flags);
		j = list_first_entry_or_null(&ending, struct job, ending);
		if (j) list_del(&j->ending);
		spin_unlock_irqrestore(&lock, flags);
		if (!j) return;
		finish(j);
	}
}
static DECLARE_TASKLET(ender, end_them);
static void finish_soon(struct job *j)
{
	unsigned long flags;
	spin_lock_irqsave(&lock, flags);
	list_add_tail(&j->ending, &ending);
	spin_unlock_irqrestore(&lock, flags);
	tasklet_schedule(&ender);
}

static void over(struct job *j, void (*end)(struct job *))
{
	if (!j->tail || j->result || j->stop) { end(j); return; }
	j->tail = false; /* a packet of nothing says "that was all" */
	j->t.length = j->t.actual = 0;
	queue_work(system_percpu_wq, &j->work);
}

/* A driver sends its urb again the moment it hears of an error. Real hardware needs time for the next error; PawOS answers at once
 * when the gadget has just been pulled out, and without a pause the two would call each other until the stack is full */
static void refused(struct work_struct *w) { finish(container_of(to_delayed_work(w), struct job, later)); }
static void refuse(struct job *j, int result)
{
	j->result = result;
	queue_delayed_work(system_percpu_wq, &j->later, 1);
}

/* Hands the job to PawOS. The answer can come before host_usb_submit() is back, so whoever is second finishes. */
static void send(struct job *j)
{
	unsigned long flags;
	bool stop, done;
	void *host = j->s->host;
	int err;

	spin_lock_irqsave(&lock, flags);
	j->sent = j->done = false;
	stop = j->stop || j->s->gone;
	refcount_inc(&j->ref);
	spin_unlock_irqrestore(&lock, flags);
	if (stop) put_job(j);
	if (stop) { refuse(j, -ENOENT); return; }

	err = host_usb_submit(host, &j->t);
	if (err != HOST_USB_OK) { put_job(j); refuse(j, linux_error(err)); return; }

	spin_lock_irqsave(&lock, flags);
	done = j->done;
	j->sent = true;
	stop = j->stop && !done;
	spin_unlock_irqrestore(&lock, flags);
	if (stop) host_usb_cancel(host, &j->t); /* not under the lock, the answer may come from in there */
	if (done && j->result) refuse(j, j->result);
	else if (done) over(j, finish_soon);
	put_job(j);
}

BORDER void kpi_usb_done(struct host_usb_transfer *t)
{
	struct job *j = container_of(t, struct job, t);
	unsigned long flags;
	bool sent;

	if (!j->result) j->result = linux_error(t->status);
	j->moved += t->actual;
	spin_lock_irqsave(&lock, flags);
	j->done = true;
	sent = j->sent;
	spin_unlock_irqrestore(&lock, flags);
	if (sent) over(j, finish);
}

/* Requests that PawOS has a call of its own for, and that wait. Everything else in here is a second round of send() */
static void job_work(struct work_struct *w)
{
	struct job *j = container_of(w, struct job, work);
	struct usb_ctrlrequest *r = (void *)j->t.setup;
	struct urb *urb = j->urb;
	struct seat *s = j->s;
	int err = HOST_USB_OK, i;

	if (!usb_pipecontrol(urb->pipe)) { send(j); return; }
	if (s->gone) { j->result = -ENODEV; finish(j); return; }

	if (r->bRequest == USB_REQ_SET_CONFIGURATION) {
		int value = le16_to_cpu(r->wValue);
		void *raw = NULL;
		u32 size = 0;
		for (i = 0; value && urb->dev->rawdescriptors && i < urb->dev->descriptor.bNumConfigurations; i++)
			if (urb->dev->config[i].desc.bConfigurationValue == value) {
				raw = urb->dev->rawdescriptors[i];
				size = le16_to_cpu(urb->dev->config[i].desc.wTotalLength);
			}
		err = value && !raw ? HOST_USB_REFUSED : host_usb_configure(s->host, raw, size);
		s->up = !err && value;
	}
	else if (r->bRequest == USB_REQ_SET_INTERFACE)
		err = host_usb_interface(s->host, le16_to_cpu(r->wIndex), le16_to_cpu(r->wValue));
	else if (r->bRequest == USB_REQ_CLEAR_FEATURE)
		err = host_usb_clear_halt(s->host, le16_to_cpu(r->wIndex) & 0xFF);
	j->result = linux_error(err);
	finish(j);
}

static bool for_pawos(const struct usb_ctrlrequest *r)
{
	return (r->bRequestType == USB_RECIP_DEVICE && r->bRequest == USB_REQ_SET_CONFIGURATION) ||
	       (r->bRequestType == USB_RECIP_INTERFACE && r->bRequest == USB_REQ_SET_INTERFACE) ||
	       (r->bRequestType == USB_RECIP_ENDPOINT && r->bRequest == USB_REQ_CLEAR_FEATURE && !r->wValue);
}
/* PawOS has done these already, or its controller does */
static bool only_nod(const struct usb_ctrlrequest *r)
{
	return r->bRequestType == USB_RECIP_DEVICE &&
	       (r->bRequest == USB_REQ_SET_ADDRESS || r->bRequest == USB_REQ_SET_SEL || r->bRequest == USB_REQ_SET_ISOCH_DELAY);
}

static int paw_enqueue(struct usb_hcd *hcd, struct urb *urb, gfp_t gfp)
{
	struct seat *s;
	struct job *j;
	unsigned long flags;
	int i, err;

	if (!urb->dev->portnum || urb->dev->portnum > PORTS) return -ENODEV;
	s = &hub_of(hcd)->seat[urb->dev->portnum - 1];
	if (urb->num_sgs) return -EINVAL; /* sg_tablesize is 0, so nobody should */

	j = kzalloc(sizeof(*j), GFP_ATOMIC);
	if (!j) return -ENOMEM;
	refcount_set(&j->ref, 1);
	j->urb = urb;
	j->s = s;
	INIT_WORK(&j->work, job_work);
	INIT_DELAYED_WORK(&j->later, refused);
	j->t.linux_urb = urb;
	j->t.buffer = urb->transfer_buffer;
	j->t.length = urb->transfer_buffer_length;
	switch (usb_pipetype(urb->pipe)) {
	case PIPE_CONTROL: j->t.type = HOST_USB_CONTROL; memcpy(j->t.setup, urb->setup_packet, 8); break;
	case PIPE_ISOCHRONOUS: j->t.type = HOST_USB_ISO; break;
	case PIPE_BULK: j->t.type = HOST_USB_BULK; break;
	default: j->t.type = HOST_USB_INT; break;
	}
	if (j->t.type != HOST_USB_CONTROL) j->t.endpoint = urb->ep->desc.bEndpointAddress;
	if (j->t.type == HOST_USB_ISO) {
		j->t.packets = urb->number_of_packets;
		j->t.packet = kcalloc(urb->number_of_packets, sizeof(*j->t.packet), GFP_ATOMIC);
		if (!j->t.packet) { kfree(j); return -ENOMEM; }
		for (i = 0; i < urb->number_of_packets; i++) {
			j->t.packet[i].offset = urb->iso_frame_desc[i].offset;
			j->t.packet[i].length = urb->iso_frame_desc[i].length;
		}
	}
	j->tail = j->t.type == HOST_USB_BULK && usb_urb_dir_out(urb) && (urb->transfer_flags & URB_ZERO_PACKET) &&
		  urb->transfer_buffer_length && !(urb->transfer_buffer_length % usb_endpoint_maxp(&urb->ep->desc));

	spin_lock_irqsave(&lock, flags);
	err = !s->taken || s->gone ? -ENODEV : usb_hcd_link_urb_to_ep(hcd, urb);
	if (!err) urb->hcpriv = j;
	spin_unlock_irqrestore(&lock, flags);
	if (err) { kfree(j->t.packet); kfree(j); return err; }

	if (j->t.type == HOST_USB_CONTROL) {
		const struct usb_ctrlrequest *r = (void *)j->t.setup;
		if (only_nod(r)) { j->moved = j->t.length; finish_soon(j); return 0; }
		if (for_pawos(r)) { queue_work(system_percpu_wq, &j->work); return 0; }
	}
	send(j);
	return 0;
}

static int paw_dequeue(struct usb_hcd *hcd, struct urb *urb, int status)
{
	unsigned long flags;
	struct job *j, *cancel = NULL;
	int err;

	spin_lock_irqsave(&lock, flags);
	err = usb_hcd_check_unlink_urb(hcd, urb, status);
	j = urb->hcpriv;
	if (!err && j) {
		j->stop = true;
		if (j->sent && !j->done) { cancel = j; refcount_inc(&j->ref); }
	}
	spin_unlock_irqrestore(&lock, flags);
	if (cancel) { host_usb_cancel(cancel->s->host, &cancel->t); put_job(cancel); }
	return err;
}

static int paw_frame(struct usb_hcd *hcd)
{
	struct hub *h = hub_of(hcd);
	unsigned long flags;
	int i, frame = 0;
	spin_lock_irqsave(&lock, flags);
	for (i = 0; i < PORTS; i++) if (h->seat[i].taken && !h->seat[i].gone) { frame = host_usb_frame(h->seat[i].host); break; }
	spin_unlock_irqrestore(&lock, flags);
	return frame;
}

/* ---- The hub, with a port per gadget ---- */

static u32 plugged(struct seat *s)
{
	bool usb3 = super(hcd_of(s->hub));
	u32 st = usb3 ? USB_SS_PORT_STAT_POWER | USB_SS_PORT_LS_U0 : USB_PORT_STAT_POWER;
	if (!s->taken || s->gone) return usb3 ? USB_SS_PORT_STAT_POWER | USB_SS_PORT_LS_RX_DETECT : st;
	st |= USB_PORT_STAT_CONNECTION;
	if (!usb3) st |= s->speed == HOST_USB_LOW ? USB_PORT_STAT_LOW_SPEED : s->speed == HOST_USB_HIGH ? USB_PORT_STAT_HIGH_SPEED : 0;
	return st;
}
static void after_reset(struct seat *s) /* with the lock */
{
	s->status = (s->status & 0xFFFF0000) | plugged(s) | USB_PORT_STAT_C_RESET << 16;
	if (s->taken && !s->gone) s->status |= USB_PORT_STAT_ENABLE;
}
static void reset_work(struct work_struct *w)
{
	struct seat *s = container_of(w, struct seat, reset);
	unsigned long flags;
	host_usb_reset(s->host);
	spin_lock_irqsave(&lock, flags);
	after_reset(s);
	spin_unlock_irqrestore(&lock, flags);
	usb_hcd_poll_rh_status(hcd_of(s->hub));
}

static int paw_hub_status(struct usb_hcd *hcd, char *buf)
{
	struct hub *h = hub_of(hcd);
	unsigned long flags;
	u16 changed = 0;
	int i;
	spin_lock_irqsave(&lock, flags);
	for (i = 0; i < PORTS; i++) if (h->seat[i].status >> 16) changed |= 2 << i;
	spin_unlock_irqrestore(&lock, flags);
	if (!changed) return 0;
	put_unaligned_le16(changed, buf);
	return 2;
}

static int paw_hub_control(struct usb_hcd *hcd, u16 request, u16 value, u16 index, char *buf, u16 length)
{
	struct hub *h = hub_of(hcd);
	struct seat *s = (index & 0xFF) >= 1 && (index & 0xFF) <= PORTS ? &h->seat[(index & 0xFF) - 1] : NULL;
	unsigned long flags;
	bool poll = false;
	int err = 0;

	spin_lock_irqsave(&lock, flags);
	switch (request) {
	case GetHubDescriptor: {
		struct usb_hub_descriptor *d = (void *)buf;
		memset(d, 0, min_t(size_t, length, sizeof(*d)));
		d->bDescriptorType = super(hcd) ? USB_DT_SS_HUB : USB_DT_HUB;
		d->bDescLength = super(hcd) ? USB_DT_SS_HUB_SIZE : USB_DT_HUB_NONVAR_SIZE + 4;
		d->bNbrPorts = PORTS;
		d->wHubCharacteristics = cpu_to_le16(HUB_CHAR_INDV_PORT_LPSM | HUB_CHAR_COMMON_OCPM);
		if (!super(hcd)) memset(&d->u.hs.DeviceRemovable[2], 0xFF, 2);
		break;
	}
	case GetHubStatus: memset(buf, 0, 4); break;
	case SetHubFeature:
	case ClearHubFeature: break;
	case DeviceRequest | USB_REQ_GET_DESCRIPTOR: /* what USB 3 hubs can do beyond the basics: nothing */
		if (!super(hcd) || value >> 8 != USB_DT_BOS || length < 5 + 10) { err = -EPIPE; break; }
		{
			static const u8 bos[15] = { 5, USB_DT_BOS, 15, 0, 1, 10, USB_DT_DEVICE_CAPABILITY, USB_SS_CAP_TYPE, 0, USB_5GBPS_OPERATION, 0, 3, 0, 0, 0 };
			memcpy(buf, bos, sizeof(bos));
			err = sizeof(bos);
		}
		break;
	case GetPortStatus:
		if (!s) { err = -EPIPE; break; }
		put_unaligned_le32(s->status, buf);
		break;
	case ClearPortFeature:
		if (!s) { err = -EPIPE; break; }
		if (value == USB_PORT_FEAT_ENABLE) s->status &= ~USB_PORT_STAT_ENABLE;
		else if (value >= 16 && value < 32) s->status &= ~(1u << value);
		else if (value == USB_PORT_FEAT_C_PORT_LINK_STATE) s->status &= ~((u32)USB_PORT_STAT_C_LINK_STATE << 16);
		else if (value == USB_PORT_FEAT_C_PORT_CONFIG_ERROR) s->status &= ~((u32)USB_PORT_STAT_C_CONFIG_ERROR << 16);
		else if (value == USB_PORT_FEAT_C_BH_PORT_RESET) s->status &= ~((u32)USB_PORT_STAT_C_BH_RESET << 16);
		break;
	case SetPortFeature:
		if (!s) { err = -EPIPE; break; }
		if (value == USB_PORT_FEAT_RESET || value == USB_PORT_FEAT_BH_PORT_RESET) {
			if (value == USB_PORT_FEAT_BH_PORT_RESET) s->status |= (u32)USB_PORT_STAT_C_BH_RESET << 16;
			if (s->up && !s->gone) { /* a driver wants a real one */
				s->status = (s->status | USB_PORT_STAT_RESET) & ~USB_PORT_STAT_ENABLE;
				queue_work(system_percpu_wq, &s->reset);
			} else { after_reset(s); poll = true; }
		}
		break;
	default: err = -EPIPE;
	}
	spin_unlock_irqrestore(&lock, flags);
	if (poll) usb_hcd_poll_rh_status(hcd);
	return err;
}

static int paw_start(struct usb_hcd *hcd)
{
	struct hub *h = hub_of(hcd);
	int i;
	for (i = 0; i < PORTS; i++) {
		h->seat[i].hub = h;
		INIT_WORK(&h->seat[i].reset, reset_work);
		h->seat[i].status = plugged(&h->seat[i]);
	}
	hcd->uses_new_polling = 1;
	hcd->state = HC_STATE_RUNNING;
	return 0;
}
static void paw_stop(struct usb_hcd *hcd) { }

#define PAW_HCD(speed_flag) { \
	.description = "pawusb", .product_desc = "PawOS's own USB", .hcd_priv_size = sizeof(struct hub), .flags = speed_flag, \
	.start = paw_start, .stop = paw_stop, .urb_enqueue = paw_enqueue, .urb_dequeue = paw_dequeue, .get_frame_number = paw_frame, \
	.hub_status_data = paw_hub_status, .hub_control = paw_hub_control }
static const struct hc_driver paw_hcd2 = PAW_HCD(HCD_USB2), paw_hcd3 = PAW_HCD(HCD_USB3);

static struct usb_hcd *get_hub(int usb3)
{
	struct usb_hcd *hcd = hubs[usb3];
	int err;
	if (hcd) return hcd;
	if (!box) {
		box = platform_device_register_simple("pawusb", -1, NULL, 0);
		if (IS_ERR(box)) { box = NULL; return NULL; }
	}
	box->dev.driver = &box_driver;
	hcd = usb_create_hcd(usb3 ? &paw_hcd3 : &paw_hcd2, &box->dev, usb3 ? "paw3" : "paw2");
	if (!hcd) return NULL;
	hcd->skip_phy_initialization = 1;
	hcd->has_tt = 1; /* slow gadgets need no help from us */
	err = usb_add_hcd(hcd, 0, 0);
	if (err) { pr_err("pawusb: no controller: %d\n", err); usb_put_hcd(hcd); return NULL; }
	return hubs[usb3] = hcd;
}

/* ---- What PawOS's side calls ---- */

static struct usb_device *gadget(struct seat *s) /* waits until Linux's hub thread is through with its round */
{
	struct usb_hcd *hcd = hcd_of(s->hub);
	struct usb_device *root = hcd->self.root_hub, *d;
	usb_lock_device(root);
	d = usb_hub_find_child(root, s - s->hub->seat + 1);
	usb_unlock_device(root);
	return d;
}

BORDER int kpi_usb_probe(void *host, int speed, void **dev)
{
	struct usb_hcd *hcd;
	struct seat *s = NULL;
	struct usb_device *d;
	unsigned long flags;
	int i;

	mutex_lock(&making);
	hcd = get_hub(speed == HOST_USB_SUPER);
	mutex_unlock(&making);
	if (!hcd) return -ENODEV;

	spin_lock_irqsave(&lock, flags);
	for (i = 0; i < PORTS && !s; i++) if (!hub_of(hcd)->seat[i].taken) s = &hub_of(hcd)->seat[i];
	if (s) {
		s->host = host;
		s->speed = speed;
		s->gone = s->up = false;
		s->taken = true;
		s->status = plugged(s) | USB_PORT_STAT_C_CONNECTION << 16;
	}
	spin_unlock_irqrestore(&lock, flags);
	if (!s) return -ENOSPC;
	*dev = s;
	usb_hcd_poll_rh_status(hcd);

	/* Linux waits a moment for the plug to settle, then asks the gadget who it is and finds its driver */
	for (i = 0; i < 200 && !s->gone; i++) {
		msleep(50);
		d = gadget(s);
		if (d && d->state == USB_STATE_CONFIGURED) return 0;
	}
	return 0; /* there, but Linux didn't get along with it: kpi_usb_driven() says 0 */
}

/* For families whose drivers bring something PawOS has to find, such as a camera */
struct usb_device *graft_usb_gadget(void *dev) { return gadget(dev); }

BORDER int kpi_usb_driven(void *dev)
{
	struct seat *s = dev;
	struct usb_device *d = gadget(s);
	int i, n = 0;
	if (d && d->actconfig)
		for (i = 0; i < d->actconfig->desc.bNumInterfaces; i++) if (d->actconfig->interface[i]->dev.driver) n++;
	return n;
}

BORDER void kpi_usb_gone(void *dev)
{
	struct seat *s = dev;
	unsigned long flags;
	bool news;
	spin_lock_irqsave(&lock, flags);
	news = s->taken && !s->gone;
	if (news) {
		s->gone = true;
		s->status = (s->status & 0xFFFF0000) | plugged(s) | USB_PORT_STAT_C_CONNECTION << 16;
	}
	spin_unlock_irqrestore(&lock, flags);
	if (news) usb_hcd_poll_rh_status(hcd_of(s->hub));
}

BORDER void kpi_usb_remove(void *dev)
{
	struct seat *s = dev;
	unsigned long flags;
	kpi_usb_gone(dev);
	while (gadget(s)) msleep(20); /* drivers let go, every urb is back */
	cancel_work_sync(&s->reset);
	spin_lock_irqsave(&lock, flags);
	s->taken = false;
	s->host = NULL;
	spin_unlock_irqrestore(&lock, flags);
}

/* When no gadget is left, before kpi_end() */
BORDER void kpi_usb_end(void)
{
	int i;
	for (i = 0; i < 2; i++) if (hubs[i]) { usb_remove_hcd(hubs[i]); usb_put_hcd(hubs[i]); hubs[i] = NULL; }
	if (box) { box->dev.driver = NULL; platform_device_unregister(box); }
	box = NULL;
}
