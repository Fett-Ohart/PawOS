/*
 * A pretend firmware for ../../kernel/nvidia/sensors.c: our pretend card can't run NVIDIA's. It answers the two questions, and
 * then writes into the page every half second like the real one. Only for a test build, never for a driver somebody gets:
 *   sed -e 's|^ssize_t graft_card_extra.*text)$|#include "HERE/nvsensors.h"\n&|' -e 's|= n->nvkm->gsp;|= pretend_gsp(n->nvkm);|' \
 *       -e 's|gsp->rm->api != r570_rm_tu102.api|0|'
 * It has no power now, only the mean, so that the way round is walked too. The clock counts the pages written.
 */
static struct nvkm_gsp *pretend;
static u8 *pretend_page;
static u64 pretend_what;
static int pretend_count;
static void pretend_write(struct work_struct *w);
static DECLARE_DELAYED_WORK(pretend_work, pretend_write);

static void pretend_part(int at, u32 a, u32 b, int words)
{
	u64 *time = (u64 *)(pretend_page + at);
	u32 *v = (u32 *)(time + 1);
	WRITE_ONCE(*time, U64_MAX); wmb();
	v[0] = a; if (words > 1) v[1] = b;
	wmb(); WRITE_ONCE(*time, ktime_get_ns());
}
static void pretend_write(struct work_struct *w)
{
	if (!pretend_what) return;
	pretend_count++;
	if (pretend_what & 1) pretend_part(72, 1000 + pretend_count, 4001, 2);
	if (pretend_what & 2) pretend_part(112, 37, 12, 2);
	if (pretend_what & 16) pretend_part(296, 47 * 256 + 128, 0, 1);
	if (pretend_what & 8) pretend_part(368, 21500, 0, 1);
	schedule_delayed_work(&pretend_work, msecs_to_jiffies(500));
}
static void *pretend_get(struct nvkm_gsp_object *o, u32 cmd, u32 size)
{
	u32 *p = kzalloc(size + 8, GFP_KERNEL);
	p[0] = cmd;
	return p + 2;
}
static int pretend_push(struct nvkm_gsp_object *o, void **argv, u32 repc)
{
	u32 *p = *argv, cmd = p[-2];
	if (cmd == CTRL_PAGE) pretend_page = phys_to_virt(*(u64 *)p);
	else pretend_what = *(u64 *)p;
	printk("pretend firmware: %x %llx %u\n", cmd, *(u64 *)p, cmd == CTRL_POLL ? p[2] : 0);
	if (cmd == CTRL_POLL && pretend_what) schedule_delayed_work(&pretend_work, msecs_to_jiffies(500));
	if (cmd == CTRL_POLL && !pretend_what) cancel_delayed_work_sync(&pretend_work);
	kfree(p - 2);
	*argv = NULL;
	return 0;
}
static struct nvkm_gsp *pretend_gsp(struct nvkm_device *d)
{
	static const struct nvkm_rm_api_ctrl ctrl = { .get = pretend_get, .push = pretend_push };
	static const struct nvkm_rm_api api = { .ctrl = &ctrl };
	static struct nvkm_rm rm = { .api = &api };
	static const struct firmware fw;

	if (pretend) return pretend;
	pretend = kzalloc(sizeof(*pretend), GFP_KERNEL);
	pretend->subdev.device = d;
	pretend->rm = &rm;
	pretend->fws.rm = &fw;
	pretend->running = true;
	pretend->internal.client.gsp = pretend;
	pretend->internal.device.subdevice.client = &pretend->internal.client;
	return pretend;
}
