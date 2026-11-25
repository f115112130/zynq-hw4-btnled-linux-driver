/*
 * btnled.c - HW4: 自製 btnled_ip (AXI4-Lite) 的 Linux driver module
 *
 * 硬體：btnled_ip_0 @ 0x43C00000, IRQ_F2P[0] = GIC 61
 *
 * 暫存器表
 *   0x00 LED         RW  bit[7:0] 直接顯示在 LED
 *   0x04 BTN         RO  bit[4:0] 去彈跳後的按鈕值
 *   0x08 IRQ_STATUS  R / 寫 1 清除  bit0 = 有按鈕按下
 *   0x0C IRQ_ENABLE  RW  bit0 = 開啟中斷輸出
 *
 * 裝置檔：/dev/btnled
 *   read()  : 阻塞等待按鈕中斷，回傳 "count btn_value\n"
 *   write() : 寫入一個數字（十進位或 0x 十六進位）到 LED
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/spinlock.h>

#define DRV_NAME        "btnled"

#define REG_LED         0x00
#define REG_BTN         0x04
#define REG_IRQ_STATUS  0x08
#define REG_IRQ_ENABLE  0x0C

struct btnled_dev {
    void __iomem *base;
    int irq;

    wait_queue_head_t wq;
    spinlock_t lock;
    unsigned int irq_count;     /* 按下次數 */
    unsigned int last_btn;      /* 最後一次按鈕值 */

    struct miscdevice misc;
};

static struct btnled_dev *g_dev;

/* ================= ISR ================= */
static irqreturn_t btnled_isr(int irq, void *data)
{
    struct btnled_dev *d = data;
    u32 btn;

    if (!(ioread32(d->base + REG_IRQ_STATUS) & 0x1))
        return IRQ_NONE;

    btn = ioread32(d->base + REG_BTN);

    /* 清除中斷（level 訊號，要在離開 ISR 前清掉） */
    iowrite32(0x1, d->base + REG_IRQ_STATUS);

    spin_lock(&d->lock);
    d->irq_count++;
    d->last_btn = btn;
    spin_unlock(&d->lock);

    pr_info(DRV_NAME ": Interrupt : %u (btn=0x%x)\n", d->irq_count, btn);
    wake_up_interruptible(&d->wq);

    return IRQ_HANDLED;
}

/* ================= file operations ================= */
struct btnled_file {
    unsigned int seen;          /* 這個 fd 已讀到的次數 */
};

static int btnled_open(struct inode *inode, struct file *filp)
{
    struct btnled_file *f = kzalloc(sizeof(*f), GFP_KERNEL);
    if (!f)
        return -ENOMEM;
    f->seen = READ_ONCE(g_dev->irq_count);
    filp->private_data = f;
    return 0;
}

static int btnled_release(struct inode *inode, struct file *filp)
{
    kfree(filp->private_data);
    return 0;
}

static ssize_t btnled_read(struct file *filp, char __user *buf,
                           size_t len, loff_t *off)
{
    struct btnled_file *f = filp->private_data;
    struct btnled_dev *d = g_dev;
    char kbuf[32];
    unsigned int cnt, btn;
    unsigned long flags;
    int n;

    if (filp->f_flags & O_NONBLOCK) {
        if (READ_ONCE(d->irq_count) == f->seen)
            return -EAGAIN;
    } else if (wait_event_interruptible(d->wq,
                   READ_ONCE(d->irq_count) != f->seen)) {
        return -ERESTARTSYS;
    }

    spin_lock_irqsave(&d->lock, flags);
    cnt = d->irq_count;
    btn = d->last_btn;
    spin_unlock_irqrestore(&d->lock, flags);
    f->seen = cnt;

    n = scnprintf(kbuf, sizeof(kbuf), "%u %u\n", cnt, btn);
    if (len < n)
        return -EINVAL;
    if (copy_to_user(buf, kbuf, n))
        return -EFAULT;
    return n;
}

static ssize_t btnled_write(struct file *filp, const char __user *buf,
                            size_t len, loff_t *off)
{
    char kbuf[16];
    unsigned int val;

    if (len == 0 || len >= sizeof(kbuf))
        return -EINVAL;
    if (copy_from_user(kbuf, buf, len))
        return -EFAULT;
    kbuf[len] = '\0';

    if (kstrtouint(strim(kbuf), 0, &val))
        return -EINVAL;

    iowrite32(val & 0xFF, g_dev->base + REG_LED);
    return len;
}

static const struct file_operations btnled_fops = {
    .owner   = THIS_MODULE,
    .open    = btnled_open,
    .release = btnled_release,
    .read    = btnled_read,
    .write   = btnled_write,
};

/* ================= probe / remove ================= */
static int btnled_probe(struct platform_device *pdev)
{
    struct btnled_dev *d;
    struct resource *res;
    int ret;

    d = devm_kzalloc(&pdev->dev, sizeof(*d), GFP_KERNEL);
    if (!d)
        return -ENOMEM;

    res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    d->base = devm_ioremap_resource(&pdev->dev, res);
    if (IS_ERR(d->base))
        return PTR_ERR(d->base);

    d->irq = platform_get_irq(pdev, 0);
    if (d->irq < 0)
        return d->irq;

    init_waitqueue_head(&d->wq);
    spin_lock_init(&d->lock);

    /* 初始化：LED 全暗、中斷先關、清掉舊狀態 */
    iowrite32(0x0, d->base + REG_LED);
    iowrite32(0x0, d->base + REG_IRQ_ENABLE);
    iowrite32(0x1, d->base + REG_IRQ_STATUS);

    ret = devm_request_irq(&pdev->dev, d->irq, btnled_isr, 0, DRV_NAME, d);
    if (ret) {
        dev_err(&pdev->dev, "request_irq %d failed: %d\n", d->irq, ret);
        return ret;
    }

    g_dev = d;
    platform_set_drvdata(pdev, d);

    d->misc.minor = MISC_DYNAMIC_MINOR;
    d->misc.name  = DRV_NAME;
    d->misc.fops  = &btnled_fops;
    d->misc.mode  = 0666;
    ret = misc_register(&d->misc);
    if (ret) {
        g_dev = NULL;
        return ret;
    }

    /* 開啟 IP 中斷輸出 */
    iowrite32(0x1, d->base + REG_IRQ_ENABLE);

    dev_info(&pdev->dev, "btnled ready: /dev/%s, base %pa, irq %d\n",
             DRV_NAME, &res->start, d->irq);
    return 0;
}

static int btnled_remove(struct platform_device *pdev)
{
    struct btnled_dev *d = platform_get_drvdata(pdev);

    iowrite32(0x0, d->base + REG_IRQ_ENABLE);
    iowrite32(0x0, d->base + REG_LED);
    misc_deregister(&d->misc);
    g_dev = NULL;
    return 0;
}

static const struct of_device_id btnled_of_match[] = {
    { .compatible = "ego,btnled" },
    { .compatible = "xlnx,btnled-ip-1.0" },   /* PetaLinux 自動產生的名稱 */
    { }
};
MODULE_DEVICE_TABLE(of, btnled_of_match);

static struct platform_driver btnled_driver = {
    .probe  = btnled_probe,
    .remove = btnled_remove,
    .driver = {
        .name = DRV_NAME,
        .of_match_table = btnled_of_match,
    },
};
module_platform_driver(btnled_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("HW4 btnled_ip (custom AXI4-Lite) button/LED driver");
