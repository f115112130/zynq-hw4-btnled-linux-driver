/*
 * btnapp.c - HW4 使用者程式：開啟裝置檔、讀寫
 *
 *   ./btnapp          等按鈕中斷，每按一次 LED 顯示次數
 *   ./btnapp 0x0F     直接把 0x0F 寫到 LED 後結束
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#define DEV "/dev/btnled"

int main(int argc, char *argv[])
{
    char buf[32];
    int fd = open(DEV, O_RDWR);
    if (fd < 0) {
        perror("open " DEV);
        return 1;
    }

    /* 寫：指定 LED 值 */
    if (argc > 1) {
        if (write(fd, argv[1], strlen(argv[1])) < 0)
            perror("write");
        close(fd);
        return 0;
    }

    printf("Waiting for button... (Ctrl+C to quit)\n");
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
        printf("Interrupt : %u  (btn = 0x%x)\n", cnt, btn);

        /* 寫：LED 顯示按下次數 */
        n = snprintf(buf, sizeof(buf), "%u", cnt);
        write(fd, buf, n);
    }

    close(fd);
    return 0;
}
