// SPDX-License-Identifier: GPL-2.0-only
#include <linux/device.h>
#include <linux/init.h>
#include <linux/input.h>
#include <linux/iio/consumer.h>
#include <linux/iio/iio.h>
#include <linux/input-event-codes.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

struct gpd_tm_state {
	struct iio_dev *indio_dev;
	struct iio_channel channels[3];
	struct input_dev *input;
	struct delayed_work work;
	struct mutex lock;
	int current_state;
	int candidate_state;
	int candidate_count;
	bool initialized;
};

static struct gpd_tm_state *gpd_tm;

static char *sensor_name = "mxc4005";
module_param(sensor_name, charp, 0644);
MODULE_PARM_DESC(sensor_name, "IIO device name used for posture detection");

static unsigned int poll_interval_ms = 200;
module_param(poll_interval_ms, uint, 0644);
MODULE_PARM_DESC(poll_interval_ms, "Polling interval in milliseconds");

static int threshold = 800;
module_param(threshold, int, 0644);
MODULE_PARM_DESC(threshold, "Absolute acceleration threshold for stable posture detection");

static int margin = 150;
module_param(margin, int, 0644);
MODULE_PARM_DESC(margin, "Dominant-axis margin over the other axes");

static unsigned int stable_samples = 3;
module_param(stable_samples, uint, 0644);
MODULE_PARM_DESC(stable_samples, "Number of matching samples required before reporting a state change");

static int gpd_tm_match_dev(struct device *dev, const void *data)
{
	struct iio_dev *indio_dev = dev_to_iio_dev(dev);
	const char *want = data;

	if (!indio_dev->name)
		return 0;

	return !strcmp(indio_dev->name, want);
}

static const struct iio_chan_spec *gpd_tm_find_axis(struct iio_dev *indio_dev,
						    enum iio_modifier modifier)
{
	int i;

	for (i = 0; i < indio_dev->num_channels; i++) {
		const struct iio_chan_spec *chan = &indio_dev->channels[i];

		if (chan->type != IIO_ACCEL || chan->output || !chan->modified)
			continue;
		if (chan->channel2 == modifier)
			return chan;
	}

	return NULL;
}

static int gpd_tm_read_xyz(struct gpd_tm_state *state, int *x, int *y, int *z)
{
	int ret;

	if (!iio_device_claim_direct(state->indio_dev))
		return -EBUSY;

	ret = iio_read_channel_raw(&state->channels[0], x);
	if (ret < 0)
		goto out;

	ret = iio_read_channel_raw(&state->channels[1], y);
	if (ret < 0)
		goto out;

	ret = iio_read_channel_raw(&state->channels[2], z);
	if (ret >= 0)
		ret = 0;

out:
	iio_device_release_direct(state->indio_dev);
	return ret;
}

/*
 * Conservative posture classifier for the Pocket 4:
 * - notebook mode when gravity is dominantly on -Y
 * - tablet mode when gravity is dominantly on -Z, +Y, or +Z
 * Ambiguous in-between positions keep the previous state.
 */
static int gpd_tm_classify(int x, int y, int z)
{
	int ax = abs(x);
	int ay = abs(y);
	int az = abs(z);

	if (y <= -threshold && ay >= az + margin && ay >= ax + margin)
		return 0;

	if (z <= -threshold && az >= ay + margin && az >= ax + margin)
		return 1;

	if (y >= threshold && ay >= az + margin && ay >= ax + margin)
		return 1;

	if (z >= threshold && az >= ay + margin && az >= ax + margin)
		return 1;

	return -1;
}

static void gpd_tm_set_state(struct gpd_tm_state *state, int new_state, int x, int y, int z)
{
	if (state->initialized && state->current_state == new_state)
		return;

	input_report_switch(state->input, SW_TABLET_MODE, new_state);
	input_sync(state->input);

	state->current_state = new_state;
	state->initialized = true;

	pr_info("gpd_pocket4_tablet_mode: state=%s x=%d y=%d z=%d\n",
		new_state ? "tablet" : "notebook", x, y, z);
}

static void gpd_tm_workfn(struct work_struct *work)
{
	struct gpd_tm_state *state = container_of(to_delayed_work(work),
						 struct gpd_tm_state, work);
	int x, y, z;
	int classified;
	int ret;

	mutex_lock(&state->lock);

	ret = gpd_tm_read_xyz(state, &x, &y, &z);
	if (ret) {
		pr_warn_ratelimited("gpd_pocket4_tablet_mode: accel read failed: %d\n", ret);
		goto out_resched;
	}

	classified = gpd_tm_classify(x, y, z);
	if (classified < 0) {
		state->candidate_state = -1;
		state->candidate_count = 0;
		goto out_resched;
	}

	if (classified == state->candidate_state) {
		state->candidate_count++;
	} else {
		state->candidate_state = classified;
		state->candidate_count = 1;
	}

	if (state->candidate_count >= stable_samples)
		gpd_tm_set_state(state, classified, x, y, z);

out_resched:
	mutex_unlock(&state->lock);
	schedule_delayed_work(&state->work, msecs_to_jiffies(poll_interval_ms));
}

static int gpd_tm_init_channels(struct gpd_tm_state *state)
{
	struct device *dev;
	const struct iio_chan_spec *chan;

	dev = bus_find_device(&iio_bus_type, NULL, sensor_name, gpd_tm_match_dev);
	if (!dev)
		return -ENODEV;

	state->indio_dev = dev_to_iio_dev(dev);

	chan = gpd_tm_find_axis(state->indio_dev, IIO_MOD_X);
	if (!chan)
		return -ENODEV;
	state->channels[0].indio_dev = state->indio_dev;
	state->channels[0].channel = chan;

	chan = gpd_tm_find_axis(state->indio_dev, IIO_MOD_Y);
	if (!chan)
		return -ENODEV;
	state->channels[1].indio_dev = state->indio_dev;
	state->channels[1].channel = chan;

	chan = gpd_tm_find_axis(state->indio_dev, IIO_MOD_Z);
	if (!chan)
		return -ENODEV;
	state->channels[2].indio_dev = state->indio_dev;
	state->channels[2].channel = chan;

	return 0;
}

static void gpd_tm_release_iio(struct gpd_tm_state *state)
{
	if (!state->indio_dev)
		return;

	iio_device_put(state->indio_dev);
	state->indio_dev = NULL;
}

static int __init gpd_tm_init(void)
{
	int ret;

	gpd_tm = kzalloc(sizeof(*gpd_tm), GFP_KERNEL);
	if (!gpd_tm)
		return -ENOMEM;

	mutex_init(&gpd_tm->lock);
	gpd_tm->current_state = -1;
	gpd_tm->candidate_state = -1;

	ret = gpd_tm_init_channels(gpd_tm);
	if (ret) {
		pr_err("gpd_pocket4_tablet_mode: failed to find IIO sensor '%s': %d\n",
		       sensor_name, ret);
		goto err_free;
	}

	gpd_tm->input = input_allocate_device();
	if (!gpd_tm->input) {
		ret = -ENOMEM;
		goto err_iio;
	}

	gpd_tm->input->name = "GPD Pocket 4 Tablet Mode Switch (kernel)";
	gpd_tm->input->phys = "gpd-pocket4/tablet-mode";
	gpd_tm->input->id.bustype = BUS_HOST;
	gpd_tm->input->id.vendor = 0x2ca3;
	gpd_tm->input->id.product = 0x0005;
	gpd_tm->input->id.version = 0x0001;

	__set_bit(EV_SW, gpd_tm->input->evbit);
	__set_bit(SW_TABLET_MODE, gpd_tm->input->swbit);

	ret = input_register_device(gpd_tm->input);
	if (ret)
		goto err_input;

	INIT_DELAYED_WORK(&gpd_tm->work, gpd_tm_workfn);
	schedule_delayed_work(&gpd_tm->work, 0);

	pr_info("gpd_pocket4_tablet_mode: loaded using IIO sensor '%s'\n", sensor_name);
	return 0;

err_input:
	input_free_device(gpd_tm->input);
	gpd_tm->input = NULL;
err_iio:
	gpd_tm_release_iio(gpd_tm);
err_free:
	kfree(gpd_tm);
	gpd_tm = NULL;
	return ret;
}

static void __exit gpd_tm_exit(void)
{
	if (!gpd_tm)
		return;

	cancel_delayed_work_sync(&gpd_tm->work);

	if (gpd_tm->input)
		input_unregister_device(gpd_tm->input);

	gpd_tm_release_iio(gpd_tm);
	kfree(gpd_tm);
	gpd_tm = NULL;

	pr_info("gpd_pocket4_tablet_mode: unloaded\n");
}

module_init(gpd_tm_init);
module_exit(gpd_tm_exit);

MODULE_AUTHOR("Pablo Jimenez Mateo");
MODULE_DESCRIPTION("GPD Pocket 4 accelerometer-backed tablet mode switch");
MODULE_LICENSE("GPL");
