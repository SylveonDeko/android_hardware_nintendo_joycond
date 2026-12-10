#include "ctlr_detector.h"

#include <android-base/logging.h>
#include <dirent.h>
#include <fcntl.h>
#include <iostream>
#include <libevdev/libevdev.h>
#include <linux/types.h>
#include <sstream>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/types.h>
#include <unistd.h>
#include <utils/Log.h>

// private
bool ctlr_detector::check_ctlr_attributes(std::string devpath) {
    struct libevdev *evdev;

    // Open device to confirm the vendor and product id, not given in uevent
    int fd = open(devpath.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        ALOGE("Failed to open %s; errno=%d", devpath.c_str(), errno);
        return false;
    }

    if (libevdev_new_from_fd(fd, &evdev)) {
        ALOGE("Failed to create evdev from fd %s", devpath.c_str());
        close(fd);
        return false;
    }

    int pid = libevdev_get_id_product(evdev);
    int vid = libevdev_get_id_vendor(evdev);
    int is_accel = libevdev_has_property(evdev, INPUT_PROP_ACCELEROMETER);

    libevdev_free(evdev);
    close(fd);

    ALOGI("Input device connected vid: 0x%04x pid: 0x%04x accel: %d", vid, pid,
          is_accel);

    if (vid != 0x57e)
        return false;

    switch (pid) {
    case 0x2006: // JoyCon L
    case 0x2007: // JoyCon R
    case 0x2009: // Pro Controller
    case 0x2017: // SNES Controller
    case 0x200e: // JoyCon Charging Grip
    case 0xf123: // Sio
        break;

    default:
        return false;
    }

    if (is_accel)
        return false;

    return true;
}

// private
void ctlr_detector::scan_removed_ctlrs() {
    // Scan all controllers we think are connected to double check they actually
    // are, removing if needed

    for (auto ctlr : ctlr_dev_map) {
        if (access(ctlr.second.c_str(), F_OK)) {
            // Controller has been disconnected, it's event file is missing
            ctlr_manager.remove_ctlr(ctlr.first);
            ctlr_dev_map.erase(ctlr.first);
            return;
        }
    }
}

// private
void ctlr_detector::add_device(const std::string &devnode) {
    std::string devpath =
        "/class/input/" + std::string(basename(devnode.c_str())) + "/device";

    if (ctlr_dev_map.count(devpath))
        return;

    if (!check_ctlr_attributes(devnode))
        return;

    // Check the MAC to handle replacements - disconnects are not reported
    // instantly so otherwise we can end up desynced
    std::ifstream funiq("/sys/" + devpath + "/uniq");
    std::string mac_addr = "";
    std::getline(funiq, mac_addr);

    if (ctlr_mac_map.count(mac_addr)) {
        // Remove old controller
        ctlr_manager.remove_ctlr(ctlr_dev_map[ctlr_mac_map[mac_addr]]);
        ctlr_dev_map.erase(ctlr_mac_map[mac_addr]);
    }

    ctlr_manager.add_ctlr(devpath, devnode);
    ALOGI("Add controller to map: %s", devpath.c_str());
    ctlr_dev_map.insert({devpath, devnode});
    ctlr_mac_map[mac_addr] = devpath;
}

// private
void ctlr_detector::epoll_event_callback(int event_fd) {
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    ssize_t len = read(event_fd, buf, sizeof(buf));

    scan_removed_ctlrs();

    for (ssize_t pos = 0; pos < len;) {
        auto *event = reinterpret_cast<struct inotify_event *>(&buf[pos]);
        pos += sizeof(struct inotify_event) + event->len;

        // Only accept event* devices
        if (!event->len || strncmp(event->name, "event", 5))
            continue;

        std::string devnode = "/dev/input/" + std::string(event->name);

        if (event->mask & IN_DELETE) {
            std::string devpath =
                "/class/input/" + std::string(event->name) + "/device";
            ctlr_dev_map.erase(devpath);
            ALOGI("Remove controller from map: %s", devpath.c_str());
            ctlr_manager.remove_ctlr(devpath);
            continue;
        }

        add_device(devnode);
    }
}

// public
ctlr_detector::ctlr_detector(ctlr_mgr &ctlr_manager, epoll_mgr &epoll_manager)
    : ctlr_manager(ctlr_manager), epoll_manager(epoll_manager) {
    struct dirent *event_dirent;
    DIR *input_dir;

    int inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_fd < 0) {
        ALOGE("Unable to create inotify fd; errno=%d", errno);
        return;
    }

    if (inotify_add_watch(inotify_fd, "/dev/input",
                          IN_CREATE | IN_ATTRIB | IN_DELETE) < 0) {
        ALOGE("Unable to watch /dev/input; errno=%d", errno);
        close(inotify_fd);
        return;
    }

    input_dir = opendir("/dev/input/");

    while ((event_dirent = readdir(input_dir)) != NULL) {
        if (strncmp(event_dirent->d_name, "event", 5))
            continue;

        add_device("/dev/input/" + std::string(event_dirent->d_name));
    }

    closedir(input_dir);

    subscriber = std::make_shared<epoll_subscriber>(
        std::vector({inotify_fd}),
        [=](int event_fd) { epoll_event_callback(event_fd); });
    epoll_manager.add_subscriber(subscriber);
}

ctlr_detector::~ctlr_detector() { epoll_manager.remove_subscriber(subscriber); }
