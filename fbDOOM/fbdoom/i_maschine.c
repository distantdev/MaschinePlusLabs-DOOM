// Maschine+ panel input for fbDOOM.
// Reads the panel HID reports over usbfs and posts Doom key and mouse events.
// Report layout is the one documented by ni-maschine-plus-demo.
//
// This file is part of the Maschine+ Doom port and is distributed under the
// GNU General Public License, version 2 or later. See COPYING.

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "d_event.h"
#include "d_player.h"
#include "doomdef.h"
#include "doomkeys.h"
#include "doomstat.h"
#include "doomtype.h"

extern int messageToPrint;
extern boolean messageNeedsInput;

#define PANEL_VID "17cc"
#define PANEL_PID "1820"

static int panel_fd = -1;
static int panel_iface = -1;
static int panel_ep_in = -1;
static int panel_ep_out = -1;
static int encoder_pos = -1;
static unsigned char prev_buttons[10];
static int held_key[80];
static unsigned char last_leds[103];
static int pad_down[16];
static char panel_sysfs[64];

static int read_sysfs(const char *path, char *out, int out_len)
{
    int fd = open(path, O_RDONLY);
    int n;

    if (fd < 0)
        return -1;
    n = read(fd, out, out_len - 1);
    close(fd);
    if (n < 0)
        return -1;
    out[n] = 0;
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r'))
        out[--n] = 0;
    return 0;
}

static void post_key(int pressed, int key)
{
    event_t event;

    event.type = pressed ? ev_keydown : ev_keyup;
    event.data1 = key;
    event.data2 = 0;
    event.data3 = 0;
    D_PostEvent(&event);
}

// Pad id 0 is the top-left pad. The right column is a health meter.
//   weapons 1 2 3, health
//   weapons 4 5 6, health
//   weapon 7, forward, use, health
//   turn left, back, turn right, health
// Fire is the encoder push. Run is SHIFT.
// Strafe is the 4D stick left and right.
static int pad_key(int pad)
{
    switch (pad)
    {
        case 0: return '1';
        case 1: return '2';
        case 2: return '3';
        case 4: return '4';
        case 5: return '5';
        case 6: return '6';
        case 8: return '7';
        case 9: return KEY_UPARROW;
        case 10: return KEY_USE;
        case 12: return KEY_LEFTARROW;
        case 13: return KEY_DOWNARROW;
        case 14: return KEY_RIGHTARROW;
        default: return 0;
    }
}

static int pad_colour(int pad)
{
    switch (pad)
    {
        case 0:
        case 1:
        case 2:
        case 4:
        case 5:
        case 6:
        case 8:
            return 11;   // weapons, blue
        case 9: return 9;    // forward, cyan
        case 10: return 5;   // use, yellow
        case 12: return 9;   // turn left, cyan
        case 13: return 9;   // back, cyan
        case 14: return 9;   // turn right, cyan
        default: return 0;
    }
}

static int health_colour(int health)
{
    if (health > 60)
        return 7;
    if (health > 30)
        return 5;
    return 1;
}

static int health_pad_level(int pad, int health)
{
    int floor;

    // Bottom pad of the right column fills first.
    if (pad == 15)
        floor = 0;
    else if (pad == 11)
        floor = 25;
    else if (pad == 7)
        floor = 50;
    else if (pad == 3)
        floor = 75;
    else
        return 0;
    if (health > floor + 25)
        return 2;
    if (health > floor)
        return 1;
    return 0;
}

static int button_key(int button)
{
    switch (button)
    {
        case 2: return menuactive ? KEY_UPARROW : KEY_PGDN;
        case 3: return menuactive ? KEY_RIGHTARROW : KEY_STRAFE_R;
        case 4: return menuactive ? KEY_DOWNARROW : KEY_DEL;
        case 5: return menuactive ? KEY_LEFTARROW : KEY_STRAFE_L;
        case 0:
            // Quit and other prompts ask for Y, not Enter.
            if (messageToPrint && messageNeedsInput)
                return 'y';
            // The menu confirms with Enter. Fire is only for play, and a
            // demo counts as a level, so Enter has to win while the menu
            // or a demo is on screen.
            if (menuactive || demoplayback || gamestate != GS_LEVEL)
                return KEY_ENTER;
            return KEY_FIRE;
        case 6: return KEY_RSHIFT; // SHIFT: run
        case 60: return KEY_ESCAPE; // FILE
        default: return 0;
    }
}

static void write_report(unsigned char id, const unsigned char *payload, int payload_len)
{
    struct usbdevfs_bulktransfer transfer;
    unsigned char data[64];

    if (panel_fd < 0 || panel_ep_out < 0 || payload_len > 63)
        return;
    data[0] = id;
    memcpy(data + 1, payload, payload_len);
    memset(&transfer, 0, sizeof(transfer));
    transfer.ep = panel_ep_out;
    transfer.len = payload_len + 1;
    transfer.timeout = 1000;
    transfer.data = data;
    ioctl(panel_fd, USBDEVFS_BULK, &transfer);
}

static unsigned char led_byte(int colour, int bright)
{
    return colour ? (unsigned char) ((colour << 2) | (bright ? 2 : 0)) : 0;
}

static void light_controls(void)
{
    unsigned char leds[103];
    int pad;

    memset(leds, 0, sizeof(leds));
    leds[58] = led_byte(5, 1);    // encoder up: look up
    leds[61] = led_byte(5, 1);    // encoder down: look down
    leds[59] = led_byte(9, 1);    // encoder left: strafe
    leds[60] = led_byte(9, 1);    // encoder right: strafe
    leds[8] = led_byte(31, 0);    // FILE: menu
    leds[44] = led_byte(31, 0);   // SHIFT: run
    for (pad = 0; pad < 16; pad++)
    {
        int colour = pad_colour(pad);
        int level = colour ? 1 : 0;

        if (pad == 3 || pad == 7 || pad == 11 || pad == 15)
        {
            int health = 0;

            if (gamestate == GS_LEVEL)
                health = players[consoleplayer].health;
            if (health < 0)
                health = 0;
            colour = health_colour(health);
            level = health_pad_level(pad, health);
            if (health > 100 && pad == 3)
            {
                colour = 31;
                level = 2;
            }
        }
        leds[87 + pad] = level ? led_byte(colour, level == 2) : 0;
    }
    if (memcmp(leds, last_leds, sizeof(leds)) == 0)
        return;
    memcpy(last_leds, leds, sizeof(leds));
    write_report(0x80, leds, 62);
    write_report(0x81, leds + 62, 41);
}

static void handle_controls(const unsigned char *report, int len)
{
    int i;
    int pos;
    int delta;
    event_t event;

    if (len < 12)
        return;

    for (i = 0; i < 80; i++)
    {
        int now = (report[1 + i / 8] >> (i % 8)) & 1;
        int was = (prev_buttons[i / 8] >> (i % 8)) & 1;
        if (now != was)
        {
            if (now)
            {
                held_key[i] = button_key(i);
                if (held_key[i])
                    post_key(1, held_key[i]);
            }
            else if (held_key[i])
            {
                // Release the key that was pressed, even if the menu
                // opened or closed while the button was held.
                post_key(0, held_key[i]);
                held_key[i] = 0;
            }
        }
    }
    memcpy(prev_buttons, report + 1, 10);

    pos = report[11] & 0x0f;
    if (encoder_pos < 0)
    {
        encoder_pos = pos;
        return;
    }
    delta = pos - encoder_pos;
    if (delta > 8)
        delta -= 16;
    else if (delta < -8)
        delta += 16;
    encoder_pos = pos;
    if (delta != 0)
    {
        event.type = ev_mouse;
        event.data1 = 0;
        event.data2 = delta * 36;
        event.data3 = 0;
        D_PostEvent(&event);
    }
}

static void handle_pads(const unsigned char *report, int len)
{
    int i;

    for (i = 1; i + 2 < len; i += 3)
    {
        int pad = report[i];
        int kind = report[i + 1] >> 4;
        int value = ((report[i + 1] & 0x0f) << 8) | report[i + 2];
        int key;

        if (pad == 0 && report[i + 1] == 0 && report[i + 2] == 0)
            break;
        if (pad < 0 || pad > 15)
            continue;
        key = pad_key(pad);
        if (!key)
            continue;
        if ((kind == 0 || kind == 1) && !pad_down[pad])
        {
            pad_down[pad] = 1;
            held_key[64 + pad] = key;
            post_key(1, key);
        }
        else if (pad_down[pad] && (kind == 2 || kind == 3 || (kind == 4 && value == 0)))
        {
            pad_down[pad] = 0;
            if (held_key[64 + pad])
                post_key(0, held_key[64 + pad]);
            held_key[64 + pad] = 0;
        }
    }
}

static int find_panel(char *devnode, int devnode_len)
{
    DIR *dir = opendir("/sys/bus/usb/devices");
    struct dirent *ent;

    if (!dir)
        return -1;
    while ((ent = readdir(dir)) != NULL)
    {
        char path[512];
        char vid[16];
        char pid[16];
        char bus[16];
        char dev[16];

        if (ent->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/idVendor", ent->d_name);
        if (read_sysfs(path, vid, sizeof(vid)) < 0)
            continue;
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/idProduct", ent->d_name);
        if (read_sysfs(path, pid, sizeof(pid)) < 0)
            continue;
        if (strcmp(vid, PANEL_VID) || strcmp(pid, PANEL_PID))
            continue;
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/busnum", ent->d_name);
        if (read_sysfs(path, bus, sizeof(bus)) < 0)
            continue;
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/devnum", ent->d_name);
        if (read_sysfs(path, dev, sizeof(dev)) < 0)
            continue;
        snprintf(devnode, devnode_len, "/dev/bus/usb/%03d/%03d", atoi(bus), atoi(dev));
        snprintf(panel_sysfs, sizeof(panel_sysfs), "%s", ent->d_name);
        closedir(dir);
        return 0;
    }
    closedir(dir);
    return -1;
}

static int find_hid(void)
{
    DIR *dir = opendir("/sys/bus/usb/devices");
    struct dirent *ent;
    char prefix[80];

    if (!dir || panel_sysfs[0] == 0)
        return -1;
    snprintf(prefix, sizeof(prefix), "%s:", panel_sysfs);
    while ((ent = readdir(dir)) != NULL)
    {
        char path[512];
        char cls[16];
        DIR *idir;
        struct dirent *ie;

        if (strncmp(ent->d_name, prefix, strlen(prefix)) != 0)
            continue;
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/bInterfaceClass", ent->d_name);
        if (read_sysfs(path, cls, sizeof(cls)) < 0 || strcmp(cls, "03"))
            continue;
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/bInterfaceNumber", ent->d_name);
        if (read_sysfs(path, cls, sizeof(cls)) < 0)
            continue;
        panel_iface = (int) strtol(cls, NULL, 16);
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s", ent->d_name);
        idir = opendir(path);
        if (!idir)
            continue;
        while ((ie = readdir(idir)) != NULL)
        {
            char ep_path[640];
            char type[32];
            char addr[16];
            int address;

            if (strncmp(ie->d_name, "ep_", 3))
                continue;
            snprintf(ep_path, sizeof(ep_path), "%s/%s/type", path, ie->d_name);
            if (read_sysfs(ep_path, type, sizeof(type)) < 0 || strcmp(type, "Interrupt"))
                continue;
            snprintf(ep_path, sizeof(ep_path), "%s/%s/bEndpointAddress", path, ie->d_name);
            if (read_sysfs(ep_path, addr, sizeof(addr)) < 0)
                continue;
            address = (int) strtol(addr, NULL, 16);
            if (address & 0x80)
                panel_ep_in = address;
            else
                panel_ep_out = address;
        }
        closedir(idir);
        if (panel_ep_in >= 0 && panel_ep_out >= 0)
        {
            closedir(dir);
            return 0;
        }
    }
    closedir(dir);
    return -1;
}

void I_InitMaschine(void)
{
    char devnode[64];
    struct usbdevfs_disconnect_claim claim;
    unsigned char standalone[32];

    if (find_panel(devnode, sizeof(devnode)) < 0 || find_hid() < 0)
    {
        printf("I_InitMaschine: panel not found\n");
        return;
    }
    panel_fd = open(devnode, O_RDWR);
    if (panel_fd < 0)
    {
        printf("I_InitMaschine: cannot open %s\n", devnode);
        return;
    }
    memset(&claim, 0, sizeof(claim));
    claim.interface = panel_iface;
    claim.flags = USBDEVFS_DISCONNECT_CLAIM_EXCEPT_DRIVER;
    memcpy(claim.driver, "usbfs", 6);
    if (ioctl(panel_fd, USBDEVFS_DISCONNECT_CLAIM, &claim) < 0)
    {
        printf("I_InitMaschine: claim failed: %s\n", strerror(errno));
        close(panel_fd);
        panel_fd = -1;
        return;
    }
    memset(standalone, 0, sizeof(standalone));
    standalone[0] = 0x01;
    standalone[1] = 0x40;
    standalone[2] = 0x02;
    write_report(0xF4, standalone, 32);
    light_controls();
    printf("I_InitMaschine: panel ready on %s interface %d\n", devnode, panel_iface);
}

void I_PollMaschine(void)
{
    int i;

    if (panel_fd < 0)
        return;
    for (i = 0; i < 32; i++)
    {
        struct usbdevfs_bulktransfer transfer;
        unsigned char report[64];
        int n;

        memset(&transfer, 0, sizeof(transfer));
        transfer.ep = panel_ep_in;
        transfer.len = sizeof(report);
        transfer.timeout = 1;
        transfer.data = report;
        n = ioctl(panel_fd, USBDEVFS_BULK, &transfer);
        if (n < 1)
            break;
        if (report[0] == 0x01)
            handle_controls(report, n);
        else if (report[0] == 0x02)
            handle_pads(report, n);
    }
    light_controls();
}
