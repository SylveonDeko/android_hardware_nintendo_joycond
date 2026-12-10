#include "ctlr_mgr.h"
#include "virt_ctlr_combined.h"
#include "virt_ctlr_passthrough.h"
#include "virt_ctlr_pro.h"

#include <fstream>
#include <iostream>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utils/Log.h>

#define FILE_PAIRS FOLDER_LAYOUT "pairs.txt"

// private
void ctlr_mgr::epoll_event_callback(int event_fd) {
    for (auto &kv : unpaired_controllers) {
        auto ctlr = kv.second;
        if (event_fd == ctlr->get_fd()) {
            ctlr->handle_events();
            switch (ctlr->get_pairing_state()) {
            case phys_ctlr::PairingState::Lone:
                ALOGI("Lone controller paired");
                add_passthrough_ctlr(ctlr);
                break;
            case phys_ctlr::PairingState::Virt_Procon:
                ALOGI("Virtual procon paired");
                add_virt_procon_ctlr(ctlr);
                break;
            case phys_ctlr::PairingState::Waiting:
                ALOGI("Waiting controller needs partner");
                if (ctlr->get_model() == phys_ctlr::Model::Left_Joycon) {
                    if (!left) {
                        left = ctlr;
                        ALOGI("Found left");
                    }
                } else {
                    if (!right) {
                        right = ctlr;
                        ALOGI("Found right");
                    }
                }
                if (left && right)
                    add_combined_ctlr();
                break;
            case phys_ctlr::PairingState::Horizontal:
                ALOGI("Joy-Con paired as a single controller");
                add_passthrough_ctlr(ctlr);
                break;
            default:
                if (left == ctlr)
                    left = nullptr;
                if (right == ctlr)
                    right = nullptr;
                break;
            }
            break;
        }
    }

    for (auto &ctlr : paired_controllers) {
        if (!ctlr)
            continue;
        if (ctlr->contains_fd(event_fd))
            ctlr->handle_events(event_fd);
    }

    if (pairing_mode()) {
        auto phys = find_phys(event_fd);
        if (phys)
            handle_gestures(phys);
    }

    deliver_home_wakes();
}

int ctlr_mgr::insert_paired(std::unique_ptr<virt_ctlr> virt) {
    int slot = -1;

    for (unsigned int i = 0; i < paired_controllers.size(); i++) {
        if (!paired_controllers[i]) {
            paired_controllers[i] = std::move(virt);
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        paired_controllers.push_back(std::move(virt));
        slot = paired_controllers.size() - 1;
    }

    publish_state();
    return slot;
}

void ctlr_mgr::add_passthrough_ctlr(std::shared_ptr<phys_ctlr> phys) {
    std::unique_ptr<virt_ctlr_passthrough> passthrough(
        new virt_ctlr_passthrough(phys));

    if (left == phys)
        left = nullptr;
    if (right == phys)
        right = nullptr;

    unpaired_controllers.erase(phys->get_devpath());
    int slot = insert_paired(std::move(passthrough));
    phys->set_player_leds_to_player(slot % 4 + 1);
}

void ctlr_mgr::add_combined_ctlr() {
    std::unique_ptr<virt_ctlr_combined> combined(
        new virt_ctlr_combined(left, right, epoll_manager, mMapping, mapLock));
    virt_ctlr_combined *virt = combined.get();
    std::shared_ptr<phys_ctlr> l = left;
    std::shared_ptr<phys_ctlr> r = right;

    ALOGI("Creating combined joy-con input");

    left = nullptr;
    right = nullptr;
    unpaired_controllers.erase(l->get_devpath());
    unpaired_controllers.erase(r->get_devpath());
    remember_pair(l->get_mac_addr(), r->get_mac_addr());

    int slot = insert_paired(std::move(combined));
    l->set_player_leds_to_player(slot % 4 + 1);
    r->set_player_leds_to_player(slot % 4 + 1);
    virt->set_player_leds_to_player(slot % 4 + 1);
}

void ctlr_mgr::add_virt_procon_ctlr(std::shared_ptr<phys_ctlr> phys) {
    std::unique_ptr<virt_ctlr_pro> procon(
        new virt_ctlr_pro(phys, epoll_manager, mMapping, mapLock));
    virt_ctlr_pro *virt = procon.get();

    ALOGI("Creating virtual pro controller input");

    unpaired_controllers.erase(phys->get_devpath());
    int slot = insert_paired(std::move(procon));
    phys->set_player_leds_to_player(slot % 4 + 1);
    virt->set_player_leds_to_player(slot % 4 + 1);
}

void ctlr_mgr::load_pairs() {
    std::ifstream reader(FILE_PAIRS);
    std::string line;

    while (std::getline(reader, line)) {
        auto sep = line.find(',');
        if (sep == std::string::npos)
            continue;
        std::string l = line.substr(0, sep);
        std::string r = line.substr(sep + 1);
        if (l.empty() || r.empty())
            continue;
        pairs[l] = r;
        pairs[r] = l;
    }
}

void ctlr_mgr::save_pairs() {
    std::ofstream writer(FILE_PAIRS);

    for (auto &kv : pairs) {
        if (kv.first < kv.second)
            writer << kv.first << "," << kv.second << std::endl;
    }
}

void ctlr_mgr::remember_pair(const std::string &l, const std::string &r) {
    if (l.empty() || r.empty())
        return;
    if (pairs.count(l) && pairs[l] == r)
        return;

    forget_pair(l);
    forget_pair(r);
    pairs[l] = r;
    pairs[r] = l;
    save_pairs();
    ALOGI("Remembered pair %s + %s", l.c_str(), r.c_str());
}

void ctlr_mgr::forget_pair(const std::string &mac) {
    auto it = pairs.find(mac);
    if (it == pairs.end())
        return;

    std::string partner = it->second;
    pairs.erase(partner);
    pairs.erase(mac);
    save_pairs();
    ALOGI("Forgot pair %s + %s", mac.c_str(), partner.c_str());
}

std::shared_ptr<phys_ctlr> ctlr_mgr::find_phys(int fd) {
    for (auto &kv : unpaired_controllers) {
        if (kv.second->get_fd() == fd)
            return kv.second;
    }
    for (auto &virt : paired_controllers) {
        if (!virt)
            continue;
        for (auto phys : virt->get_phys_ctlrs()) {
            if (phys->get_fd() == fd)
                return phys;
        }
    }
    return nullptr;
}

std::shared_ptr<phys_ctlr> ctlr_mgr::find_single(const std::string &mac) {
    if (mac.empty())
        return nullptr;

    for (auto &virt : paired_controllers) {
        if (!virt || virt->get_macs().size() != 1)
            continue;
        auto physes = virt->get_phys_ctlrs();
        if (physes.size() != 1 || physes[0]->get_mac_addr() != mac ||
            physes[0]->is_serial_ctlr())
            continue;
        auto model = physes[0]->get_model();
        if (model != phys_ctlr::Model::Left_Joycon &&
            model != phys_ctlr::Model::Right_Joycon)
            continue;
        return physes[0];
    }
    return nullptr;
}

bool ctlr_mgr::pairing_mode() {
    pthread_mutex_lock(&mapLock);
    bool on = mMapping.pairing_mode;
    pthread_mutex_unlock(&mapLock);
    return on;
}

void ctlr_mgr::merge_pair(std::shared_ptr<phys_ctlr> l,
                          std::shared_ptr<phys_ctlr> r) {
    for (auto &virt : paired_controllers) {
        if (virt && (virt->contains_phys_ctlr(l) || virt->contains_phys_ctlr(r)))
            virt = nullptr;
    }
    for (auto phys : {l, r}) {
        phys->grab();
        if (fchmod(phys->get_fd(), S_IRUSR | S_IWUSR))
            ALOGE("Failed to change evdev permissions; %s", strerror(errno));
        unpaired_controllers.erase(phys->get_devpath());
    }

    left = l;
    right = r;
    add_combined_ctlr();
}

void ctlr_mgr::split_pair(std::shared_ptr<phys_ctlr> phys) {
    for (auto &virt : paired_controllers) {
        if (!virt || !virt->contains_phys_ctlr(phys) ||
            virt->get_macs().size() != 2)
            continue;

        ALOGI("Splitting pair into single controllers");
        auto physes = virt->get_phys_ctlrs();
        for (auto &mac : virt->get_macs())
            forget_pair(mac);
        virt = nullptr;
        for (auto p : physes)
            add_passthrough_ctlr(p);
        publish_state();
        return;
    }
}

void ctlr_mgr::handle_gestures(std::shared_ptr<phys_ctlr> phys) {
    if (phys->is_serial_ctlr())
        return;

    bool is_left = phys->get_model() == phys_ctlr::Model::Left_Joycon;
    bool is_right = phys->get_model() == phys_ctlr::Model::Right_Joycon;
    if (!is_left && !is_right)
        return;

    int sl = is_left ? BTN_TR : BTN_TL;
    int sr = is_left ? BTN_TR2 : BTN_TL2;
    if (phys->is_held(sl) && phys->is_held(sr)) {
        split_pair(phys);
        return;
    }

    if (!phys->is_held(is_left ? BTN_TL : BTN_TR))
        return;

    std::shared_ptr<phys_ctlr> other;
    auto consider = [&](std::shared_ptr<phys_ctlr> p) {
        if (!p || p == phys || p->is_serial_ctlr())
            return;
        if (is_left && p->get_model() == phys_ctlr::Model::Right_Joycon &&
            p->is_held(BTN_TR))
            other = p;
        if (is_right && p->get_model() == phys_ctlr::Model::Left_Joycon &&
            p->is_held(BTN_TL))
            other = p;
    };
    for (auto &kv : unpaired_controllers)
        consider(kv.second);
    for (auto &virt : paired_controllers) {
        if (!virt)
            continue;
        for (auto p : virt->get_phys_ctlrs())
            consider(p);
    }
    if (!other)
        return;

    for (auto &virt : paired_controllers) {
        if (virt && virt->contains_phys_ctlr(phys) &&
            virt->contains_phys_ctlr(other))
            return;
    }

    ALOGI("Pairing gesture: joining two Joy-Cons");
    split_pair(phys);
    split_pair(other);
    merge_pair(is_left ? phys : other, is_left ? other : phys);
}

void ctlr_mgr::publish_state() {
    std::vector<ctlr_info> list;

    for (unsigned int i = 0; i < paired_controllers.size(); i++) {
        auto &virt = paired_controllers[i];
        if (!virt)
            continue;
        auto physes = virt->get_phys_ctlrs();
        auto macs = virt->get_macs();
        for (auto &mac : macs) {
            ctlr_info info;
            info.mac = mac;
            info.model = static_cast<int>(phys_ctlr::Model::Unknown);
            info.player = i % 4 + 1;
            info.serial = false;
            info.connected = false;
            for (auto p : physes) {
                if (p->get_mac_addr() != mac)
                    continue;
                info.model = static_cast<int>(p->get_model());
                info.serial = p->is_serial_ctlr();
                info.connected = true;
            }
            if (macs.size() == 2)
                info.partner = macs[0] == mac ? macs[1] : macs[0];
            list.push_back(info);
        }
    }
    for (auto &kv : unpaired_controllers) {
        ctlr_info info;
        info.mac = kv.second->get_mac_addr();
        info.model = static_cast<int>(kv.second->get_model());
        info.player = 0;
        info.serial = kv.second->is_serial_ctlr();
        info.connected = true;
        list.push_back(info);
    }

    pthread_mutex_lock(&mapLock);
    mMapping.controllers = list;
    pthread_mutex_unlock(&mapLock);
}

// public
ctlr_mgr::ctlr_mgr(epoll_mgr &epoll_manager, struct mapping &mMapping,
                   pthread_mutex_t &mapLock)
    : epoll_manager(epoll_manager), unpaired_controllers(), subscribers(),
      paired_controllers(), mMapping(mMapping), mapLock(mapLock) {
    load_pairs();
}

ctlr_mgr::~ctlr_mgr() {}

void ctlr_mgr::add_ctlr(const std::string &devpath,
                        const std::string &devname) {
    std::shared_ptr<phys_ctlr> phys = nullptr;

    if (!unpaired_controllers.count(devpath)) {
        ALOGI("Creating new phys_ctlr for %s", devname.c_str());
        phys.reset(new phys_ctlr(devpath, devname));
        unpaired_controllers[devpath] = phys;
        phys->blink_player_leds();
        subscribers[devpath] = std::make_shared<epoll_subscriber>(
            std::vector({phys->get_fd()}),
            [=](int event_fd) { epoll_event_callback(event_fd); });
        epoll_manager.add_subscriber(subscribers[devpath]);
    } else {
        ALOGE("Attempting to add existing phys_ctlr to controller manager");
        return;
    }

    // See if this controller belongs to a "stale" controller
    for (unsigned int i = 0; i < stale_controllers.size(); i++) {
        auto &virt = stale_controllers[i];

        if (!virt)
            continue;

        if (virt->mac_belongs(phys->get_mac_addr())) {
            bool found_slot = false;
            ALOGI("Re-pairing stale controller");
            for (unsigned int i = 0; i < paired_controllers.size(); i++) {
                if (!paired_controllers[i]) {
                    found_slot = true;
                    paired_controllers[i] = std::move(virt);
                    break;
                }
            }
            if (!found_slot)
                paired_controllers.push_back(std::move(virt));
            stale_controllers.erase(stale_controllers.begin() + i);
            break;
        }
    }

    // Check if a controller with this MAC already exists in a combined
    // controller
    for (unsigned int i = 0; i < paired_controllers.size(); i++) {
        auto &virt = paired_controllers[i];

        if (!virt)
            continue;

        if (virt->supports_hotplug()) {
            bool found;
            for (auto phys2 : virt->get_phys_ctlrs()) {
                if (phys->get_mac_addr() == phys2->get_mac_addr() &&
                    phys->get_mac_addr() != "") {
                    ALOGI(
                        "Replacing controller (likely a BT to serial switch)");
                    if (subscribers.count(phys2->get_devpath())) {
                        epoll_manager.remove_subscriber(
                            subscribers[phys2->get_devpath()]);
                        subscribers.erase(phys2->get_devpath());
                    }
                    virt->remove_phys_ctlr(phys2);
                    phys->set_player_leds_to_player(i % 4 + 1);
                    virt->add_phys_ctlr(phys);
                    unpaired_controllers.erase(phys->get_devpath());
                    found = true;
                    break;
                }
            }
            if (found)
                break;
        }
    }

    // Now check if this is a reconnecting joy-con
    for (unsigned int i = 0; i < paired_controllers.size(); i++) {
        auto &virt = paired_controllers[i];

        if (!virt)
            continue;

        if (((virt->needs_model() == phys->get_model() &&
              phys->get_model() != phys_ctlr::Model::Unknown) ||
             virt->no_ctlrs_left()) &&
            virt->supports_hotplug()) {
            ALOGI("Detected reconnected joy-con");
            phys->set_player_leds_to_player(i % 4 + 1);
            virt->add_phys_ctlr(phys);
            unpaired_controllers.erase(phys->get_devpath());
        }
    }

    if (unpaired_controllers.count(devpath) && !phys->is_serial_ctlr() &&
        pairs.count(phys->get_mac_addr())) {
        bool is_left = phys->get_model() == phys_ctlr::Model::Left_Joycon;
        bool is_right = phys->get_model() == phys_ctlr::Model::Right_Joycon;
        auto partner = find_single(pairs[phys->get_mac_addr()]);

        if (partner && (is_left || is_right)) {
            ALOGI("Rejoining remembered pair");
            merge_pair(is_left ? phys : partner, is_left ? partner : phys);
        }
    }

    // check if we're already ready to pair this contoller
    if (unpaired_controllers.count(devpath))
        epoll_event_callback(unpaired_controllers[devpath]->get_fd());
    deliver_home_wakes();
    publish_state();
}

void ctlr_mgr::remove_ctlr(const std::string &devpath) {
    if (subscribers.count(devpath)) {
        epoll_manager.remove_subscriber(subscribers[devpath]);
        subscribers.erase(devpath);
    }
    if (unpaired_controllers.count(devpath)) {
        ALOGI("Removing %s from unpaired list", devpath.c_str());
        auto phys = unpaired_controllers[devpath];
        if (phys == left)
            left = nullptr;
        if (phys == right)
            right = nullptr;
        unpaired_controllers.erase(devpath);
    }
    for (auto &ctlr : paired_controllers) {
        if (!ctlr)
            continue;
        bool found = false;
        for (auto phys : ctlr->get_phys_ctlrs()) {
            if (phys->get_devpath() == devpath) {
                bool reattachable = phys->is_serial_ctlr() ||
                                    ctlr->mac_belongs(phys->get_mac_addr());

                if (ctlr->supports_hotplug())
                    ctlr->remove_phys_ctlr(phys);

                if (ctlr->no_ctlrs_left()) {
                    if (reattachable) {
                        ALOGI("All controllers disconnected; keep ctlr alive");
                        stale_controllers.push_back(std::move(ctlr));
                    } else {
                        ALOGI("unpairing controller");
                    }
                    ctlr = nullptr;
                }

                found = true;
                break;
            }
        }
        if (found)
            break;
    }
    publish_state();
}

void ctlr_mgr::deliver_home_wakes() {
    for (auto &virt : paired_controllers) {
        if (!virt)
            continue;
        for (auto phys : virt->get_phys_ctlrs()) {
            if (phys->take_home_wake()) {
                ALOGI("Sending the HOME press that woke the console");
                phys->send_home_press();
            }
        }
    }
}
