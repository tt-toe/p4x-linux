/* SPDX-License-Identifier: GPL-2.0-only */
/* Minimal kernel stub header for host-side testing of faces3-kbd.c */
#ifndef _FACES3_KSTUB_H_
#define _FACES3_KSTUB_H_

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef long ssize_t;

#define BIT(nr) (1UL << (nr))
#define GFP_KERNEL 0
#define BUS_I2C 0x18
#define I2C_M_RD 0x0001
#define IRQF_TRIGGER_FALLING 0x0002
#define IRQF_ONESHOT 0x2000
#define IRQ_HANDLED 1
typedef int irqreturn_t;

#define EV_KEY 0x01
#define EV_REP 0x14

/* Standard Linux input-event-codes.h values */
#define KEY_ESC 1
#define KEY_1 2
#define KEY_2 3
#define KEY_3 4
#define KEY_4 5
#define KEY_5 6
#define KEY_6 7
#define KEY_7 8
#define KEY_8 9
#define KEY_9 10
#define KEY_0 11
#define KEY_MINUS 12
#define KEY_EQUAL 13
#define KEY_BACKSPACE 14
#define KEY_TAB 15
#define KEY_Q 16
#define KEY_W 17
#define KEY_E 18
#define KEY_R 19
#define KEY_T 20
#define KEY_Y 21
#define KEY_U 22
#define KEY_I 23
#define KEY_O 24
#define KEY_P 25
#define KEY_LEFTBRACE 26
#define KEY_RIGHTBRACE 27
#define KEY_ENTER 28
#define KEY_LEFTCTRL 29
#define KEY_A 30
#define KEY_S 31
#define KEY_D 32
#define KEY_F 33
#define KEY_G 34
#define KEY_H 35
#define KEY_J 36
#define KEY_K 37
#define KEY_L 38
#define KEY_SEMICOLON 39
#define KEY_APOSTROPHE 40
#define KEY_GRAVE 41
#define KEY_LEFTSHIFT 42
#define KEY_BACKSLASH 43
#define KEY_Z 44
#define KEY_X 45
#define KEY_C 46
#define KEY_V 47
#define KEY_B 48
#define KEY_N 49
#define KEY_M 50
#define KEY_COMMA 51
#define KEY_DOT 52
#define KEY_SLASH 53
#define KEY_LEFTALT 56
#define KEY_SPACE 57
#define KEY_HOME 102
#define KEY_UP 103
#define KEY_PAGEUP 104
#define KEY_LEFT 105
#define KEY_RIGHT 106
#define KEY_END 107
#define KEY_DOWN 108
#define KEY_PAGEDOWN 109
#define KEY_INSERT 110
#define KEY_DELETE 111

#ifndef TEST_HZ
#define TEST_HZ 100
#endif

extern unsigned long jiffies;

static inline unsigned long msecs_to_jiffies(unsigned int m)
{
	return ((unsigned long)m * TEST_HZ + 999) / 1000;
}

static inline bool time_before_eq(unsigned long a, unsigned long b)
{
	return (long)(b - a) >= 0;
}

#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))

struct device {
	void *driver_data;
};

struct device_attribute {
	const char *name;
};

struct attribute {
	const char *name;
};

struct attribute_group {
	struct attribute **attrs;
};

#define DEVICE_ATTR_RO(_name) \
	struct { struct attribute attr; ssize_t (*show)(struct device *, struct device_attribute *, char *); } \
		dev_attr_##_name = { { #_name }, _name##_show }

#define ATTRIBUTE_GROUPS(_name) \
	static const struct attribute_group _name##_group = { .attrs = _name##_attrs }; \
	static const struct attribute_group *_name##_groups[] = { &_name##_group, NULL }

struct of_device_id {
	const char *compatible;
};

struct i2c_device_id {
	const char *name;
};

struct i2c_adapter {
	int dummy;
};

struct i2c_msg {
	u16 addr;
	u16 flags;
	u16 len;
	u8 *buf;
};

struct i2c_client {
	u16 addr;
	int irq;
	struct i2c_adapter *adapter;
	struct device dev;
};

struct device_driver {
	const char *name;
	const struct of_device_id *of_match_table;
	const struct attribute_group **dev_groups;
};

struct i2c_driver {
	struct device_driver driver;
	int (*probe)(struct i2c_client *client);
	void (*remove)(struct i2c_client *client);
	const struct i2c_device_id *id_table;
};

struct work_struct {
	void (*func)(struct work_struct *work);
};

struct delayed_work {
	struct work_struct work;
	unsigned long delay;
	bool scheduled;
};

struct input_id {
	u16 bustype;
	u16 vendor;
	u16 product;
	u16 version;
};

struct input_dev {
	const char *name;
	const char *phys;
	struct input_id id;
	unsigned long evbit[2];
	unsigned long keybit[16];
};

static inline void __set_bit(int nr, unsigned long *addr)
{
	addr[nr / (8 * sizeof(unsigned long))] |=
		1UL << (nr % (8 * sizeof(unsigned long)));
}

static inline struct i2c_client *to_i2c_client(struct device *d)
{
	return container_of(d, struct i2c_client, dev);
}

static inline void i2c_set_clientdata(struct i2c_client *c, void *data)
{
	c->dev.driver_data = data;
}

static inline void *i2c_get_clientdata(const struct i2c_client *c)
{
	return c->dev.driver_data;
}

static inline void *devm_kzalloc(struct device *dev, size_t sz, int gfp)
{
	(void)dev;
	(void)gfp;
	return calloc(1, sz);
}

static inline struct input_dev *devm_input_allocate_device(struct device *dev)
{
	(void)dev;
	return calloc(1, sizeof(struct input_dev));
}

static inline int input_register_device(struct input_dev *dev)
{
	(void)dev;
	return 0;
}

static inline void INIT_DELAYED_WORK(struct delayed_work *dw,
				     void (*fn)(struct work_struct *))
{
	dw->work.func = fn;
	dw->delay = 0;
	dw->scheduled = false;
}

static inline bool schedule_delayed_work(struct delayed_work *dw,
					 unsigned long delay)
{
	dw->delay = delay;
	dw->scheduled = true;
	return true;
}

static inline bool cancel_delayed_work_sync(struct delayed_work *dw)
{
	dw->scheduled = false;
	return true;
}

static inline int devm_request_threaded_irq(struct device *dev, unsigned int irq,
					    void *handler,
					    irqreturn_t (*thread_fn)(int, void *),
					    unsigned long flags,
					    const char *name, void *dev_id)
{
	(void)dev; (void)irq; (void)handler; (void)thread_fn;
	(void)flags; (void)name; (void)dev_id;
	return 0;
}

#define sysfs_emit(buf, fmt, ...) sprintf(buf, fmt, ##__VA_ARGS__)
#define dev_info(dev, fmt, ...) ((void)(dev))
#define dev_warn(dev, fmt, ...) ((void)(dev))
#define MODULE_DEVICE_TABLE(type, name)
#define MODULE_AUTHOR(s)
#define MODULE_DESCRIPTION(s)
#define MODULE_LICENSE(s)
#define module_i2c_driver(drv) static struct i2c_driver * const _test_drv = &(drv)

/* Implemented by harness.c */
int i2c_master_send(const struct i2c_client *client, const char *buf, int count);
int i2c_master_recv(const struct i2c_client *client, char *buf, int count);
int i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);
void input_report_key(struct input_dev *dev, unsigned int code, int value);
void input_sync(struct input_dev *dev);
int device_property_read_u32(struct device *dev, const char *propname, u32 *val);
bool device_property_read_bool(struct device *dev, const char *propname);

#endif
