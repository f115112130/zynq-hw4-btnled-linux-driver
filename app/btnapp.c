/*
 * btnapp.c - HW4 使用者程式：開啟裝置檔、讀寫
 *
 *   ./btnapp            等按鈕中斷，每按一次 LED 顯示總次數
 *   ./btnapp 0x0F       直接把 0x0F 寫到 LED 後結束
 *   ./btnapp 0x0F -w    先把 0x0F 寫到 LED，接著等按鈕中斷；
 *                       每按一次 LED = 0x0F + 本次執行按下的次數
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#define DEV "/dev/btnled"

static int led_write(int fd, unsigned int val)
{
    char buf[16];
    int n = snprintf(buf, sizeof(buf), "%u", val & 0xFF);
    if (write(fd, buf, n) < 0) {
        perror("write");
        return -1;
    }
    return 0;
}

int main(int argc, char *argv[])
{
    char buf[32];
    int wait_after_set = 0;
    unsigned int start = 0, presses = 0;
    int fd = open(DEV, O_RDWR);
    if (fd < 0) {
        perror("open " DEV);
        return 1;
    }

    /* 寫：指定 LED 值 */
    if (argc > 1) {
        char *end;
        start = (unsigned int)strtoul(argv[1], &end, 0);
        if (*end != '\0') {
            fprintf(stderr, "usage: %s [value [-w]]   e.g. %s 0x0F -w\n", argv[0], argv[0]);
            close(fd);
            return 1;
        }
        wait_after_set = (argc > 2 && strcmp(argv[2], "-w") == 0);
        if (led_write(fd, start) < 0) {
            close(fd);
            return 1;
        }
        if (!wait_after_set) {
            close(fd);
            return 0;
        }
        printf("LED = 0x%02x, waiting for button... (Ctrl+C to quit)\n", start & 0xFF);
    } else {
        printf("Waiting for button... (Ctrl+C to quit)\n");
    }

    while (1) {
        /* 讀：阻塞直到按鈕中斷 */
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n <= 0) {
            perror("read");
            break;
        }
        buf[n] = '\0';

        unsigned int cnt, btn;
        sscanf(buf, "%u %u", &cnt, &btn);

        if (wait_after_set) {
            /* LED 從指定值開始往上加 */
            presses++;
            unsigned int led = (start + presses) & 0xFF;
            printf("Interrupt : %u  (btn = 0x%x)  LED = 0x%02x\n", cnt, btn, led);
            led_write(fd, led);
        } else {
            /* LED 顯示總按下次數 */
            printf("Interrupt : %u  (btn = 0x%x)\n", cnt, btn);
            led_write(fd, cnt);
        }
    }

    close(fd);
    return 0;
}
