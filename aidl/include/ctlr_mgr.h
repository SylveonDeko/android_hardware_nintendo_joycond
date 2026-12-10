#ifndef JOYCOND_CTLR_MANAGER_H
#define JOYCOND_CTLR_MANAGER_H

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "epoll_mgr.h"
#include "phys_ctlr.h"
#include "virt_ctlr.h"

class ctlr_mgr {
  private:
    epoll_mgr &epoll_manager;
    std::map<std::string, std::shared_ptr<phys_ctlr>> unpaired_controllers;
    std::map<std::string, std::shared_ptr<epoll_subscriber>> subscribers;
    std::vector<std::unique_ptr<virt_ctlr>> paired_controllers;
    std::vector<std::unique_ptr<virt_ctlr>> stale_controllers;
    std::map<std::string, std::string> pairs;

    std::shared_ptr<phys_ctlr> left;
    std::shared_ptr<phys_ctlr> right;

    void epoll_event_callback(int event_fd);
    int insert_paired(std::unique_ptr<virt_ctlr> virt);
    void add_passthrough_ctlr(std::shared_ptr<phys_ctlr> phys);
    void add_combined_ctlr();
    void add_virt_procon_ctlr(std::shared_ptr<phys_ctlr> phys);

    void load_pairs();
    void save_pairs();
    void remember_pair(const std::string &l, const std::string &r);
    void forget_pair(const std::string &mac);
    std::shared_ptr<phys_ctlr> find_phys(int fd);
    std::shared_ptr<phys_ctlr> find_single(const std::string &mac);
    bool pairing_mode();
    void merge_pair(std::shared_ptr<phys_ctlr> l, std::shared_ptr<phys_ctlr> r);
    void split_pair(std::shared_ptr<phys_ctlr> phys);
    void handle_gestures(std::shared_ptr<phys_ctlr> phys);
    void publish_state();
    void deliver_home_wakes();

    struct mapping &mMapping;
    pthread_mutex_t &mapLock;

  public:
    ctlr_mgr(epoll_mgr &epoll_manager, struct mapping &mMapping,
             pthread_mutex_t &mapLock);
    ~ctlr_mgr();

    void add_ctlr(const std::string &devpath, const std::string &devname);
    void remove_ctlr(const std::string &devpath);
};

#endif
