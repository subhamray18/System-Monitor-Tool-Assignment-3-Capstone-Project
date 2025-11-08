

// main.cpp
// Build: g++ -std=c++17 main.cpp -lncurses -o sysmon
#include <bits/stdc++.h>
#include <dirent.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pwd.h>
#include <signal.h>
#include <ncurses.h>
#include <fcntl.h>

using namespace std;

struct CpuSnapshot {
    unsigned long long user=0, nice=0, system=0, idle=0, iowait=0, irq=0, softirq=0, steal=0;
    unsigned long long total() const { return user+nice+system+idle+iowait+irq+softirq+steal; }
};

struct ProcInfo {
    int pid;
    string user;
    string cmd;
    unsigned long long utime=0, stime=0;
    unsigned long long total_time() const { return utime+stime; }
    long rss_pages=0;
    double cpu_pct=0.0;
    double mem_pct=0.0;
};

static long Hertz = sysconf(_SC_CLK_TCK);
static long PageSize_kb = sysconf(_SC_PAGESIZE) / 1024;

CpuSnapshot read_cpu() {
    CpuSnapshot c;
    FILE *f = fopen("/proc/stat","r");
    if(!f) return c;
    char line[512];
    if(fgets(line,sizeof(line),f)) {
        string s(line);
        istringstream iss(s);
        string cpu;
        iss >> cpu >> c.user >> c.nice >> c.system >> c.idle >> c.iowait >> c.irq >> c.softirq >> c.steal;
    }
    fclose(f);
    return c;
}

unsigned long long get_total_mem_kb() {
    FILE* f = fopen("/proc/meminfo","r");
    if(!f) return 1;
    char key[256];
    unsigned long long val=0;
    while(fscanf(f, "%255s %llu kB\n", key, &val) == 2) {
        if(string(key) == "MemTotal:") { fclose(f); return val; }
    }
    fclose(f);
    return 1;
}

string uid_to_user(uid_t uid) {
    struct passwd *pw = getpwuid(uid);
    if(pw) return string(pw->pw_name);
    return to_string(uid);
}

ProcInfo parse_proc(pid_t pid) {
    ProcInfo p; p.pid = pid;
    string base = "/proc/" + to_string(pid) + "/";
    string statfile = base + "stat";
    FILE* f = fopen(statfile.c_str(), "r");
    if(f) {
        char buf[4096];
        if(fgets(buf, sizeof(buf), f)) {
            string s(buf);
            auto pos = s.find_last_of(')');
            string after = s.substr(pos+2);
            int parsed_pid=0; char comm[256];
            sscanf(s.c_str(), "%d (%255[^)])", &parsed_pid, comm);
            p.cmd = string(comm);
            istringstream iss(after);
            vector<string> toks;
            string t;
            while(iss >> t) toks.push_back(t);
            if(toks.size() >= 22) {
                p.utime = stoull(toks[11]);
                p.stime = stoull(toks[12]);
                p.rss_pages = stol(toks[21]);
            }
        }
        fclose(f);
    }
    string statusfile = base + "status";
    f = fopen(statusfile.c_str(), "r");
    if(f) {
        char key[256];
        unsigned int uid=0;
        while(fscanf(f, "%255s", key) == 1) {
            if(string(key) == "Uid:") {
                if(fscanf(f, "%u", &uid) == 1) { p.user = uid_to_user(uid); break; }
            }
            fgets(key, 1, f);
        }
        fclose(f);
    }
    return p;
}

vector<int> list_pids() {
    vector<int> pids;
    DIR* d = opendir("/proc");
    if(!d) return pids;
    struct dirent *ent;
    while((ent = readdir(d)) != NULL) {
        if(ent->d_type == DT_DIR) {
            const char* name = ent->d_name;
            bool digit = true;
            for(const char* c = name; *c; ++c) if(!isdigit(*c)) { digit=false; break; }
            if(digit) pids.push_back(atoi(name));
        }
    }
    closedir(d);
    return pids;
}

int main() {
    initscr(); cbreak(); noecho(); keypad(stdscr, TRUE); nodelay(stdscr, TRUE);
    curs_set(0);

    int refresh_seconds = 2;
    bool sort_by_cpu = true;
    int highlight = 0;

    long total_mem_kb = get_total_mem_kb();
    Hertz = sysconf(_SC_CLK_TCK);
    PageSize_kb = sysconf(_SC_PAGESIZE) / 1024;

    CpuSnapshot prev_cpu = read_cpu();
    map<int, unsigned long long> prev_proc_time;

    while(true) {
        clear();
        FILE* upf = fopen("/proc/uptime","r"); double uptime=0.0; if(upf){ fscanf(upf, "%lf", &uptime); fclose(upf);} 
        double load1=0; FILE* lf = fopen("/proc/loadavg","r"); if(lf){ fscanf(lf, "%lf", &load1); fclose(lf); }

        CpuSnapshot cur_cpu = read_cpu();
        unsigned long long totald = cur_cpu.total() - prev_cpu.total();

        mvprintw(0,0, "System Monitor Tool (LSP)    Uptime: %02d:%02d:%02d   Load: %.2f", (int)uptime/3600, ((int)uptime%3600)/60, (int)uptime%60, load1);
        unsigned long long mem_free_kb=0, mem_avail_kb=0;
        FILE* mf = fopen("/proc/meminfo","r");
        if(mf){
            char key[256]; unsigned long long val;
            while(fscanf(mf, "%255s %llu kB\n", key, &val) == 2) {
                string k(key);
                if(k=="MemFree:") mem_free_kb = val;
                if(k=="MemAvailable:") mem_avail_kb = val;
            }
            fclose(mf);
        }
        unsigned long long mem_used = total_mem_kb - mem_avail_kb;
        mvprintw(1,0, "CPU: --%%   Mem: %llu/%llu MB (%.1f%%)   Refresh: %ds   Sort: %s", mem_used/1024, total_mem_kb/1024, (100.0*mem_used/total_mem_kb), refresh_seconds, sort_by_cpu?"CPU":"MEM");

        vector<ProcInfo> procs;
        vector<int> pids = list_pids();
        for(int pid: pids) {
            ProcInfo pi = parse_proc(pid);
            unsigned long long prev_pt = prev_proc_time[pid];
            unsigned long long cur_pt = pi.total_time();
            double cpu = 0.0;
            if(totald > 0) cpu = 100.0 * double(cur_pt - prev_pt) / double(totald);
            pi.cpu_pct = cpu;
            pi.mem_pct = double(pi.rss_pages * PageSize_kb) / double(total_mem_kb) * 100.0;
            procs.push_back(pi);
            prev_proc_time[pid] = cur_pt;
        }

        if(sort_by_cpu) sort(procs.begin(), procs.end(), [](const ProcInfo&a,const ProcInfo&b){ return a.cpu_pct > b.cpu_pct; });
        else sort(procs.begin(), procs.end(), [](const ProcInfo&a,const ProcInfo&b){ return a.mem_pct > b.mem_pct; });

        mvprintw(3,0, "%-6s %-8s %-6s %-6s %-9s %s", "PID","USER","CPU%","MEM%","RSS(KB)","COMMAND");
        int rows, cols; getmaxyx(stdscr, rows, cols);
        int start = 4;
        int visible = rows - start - 2;
        if(highlight >= (int)procs.size()) highlight = (int)procs.size()-1;
        if(highlight < 0) highlight = 0;
        int top = 0;
        if(highlight >= visible) top = highlight - visible + 1;

        for(int i=0;i<min((int)procs.size(), visible); ++i) {
            int idx = i + top;
            if(idx >= (int)procs.size()) break;
            ProcInfo &p = procs[idx];
            if(idx == highlight) attron(A_REVERSE);
            mvprintw(start + i, 0, "%-6d %-8s %5.1f %-6.1f %-9ld %s", p.pid, p.user.c_str(), p.cpu_pct, p.mem_pct, p.rss_pages * PageSize_kb, p.cmd.c_str());
            if(idx == highlight) attroff(A_REVERSE);
        }

        mvprintw(rows-1, 0, "Commands: q=quit  s=toggle sort  UP/DOWN=move  k=kill  +/-=refresh interval");
        refresh();

        int slept = 0;
        int step_ms = 100;
        bool quit = false;
        while(slept < refresh_seconds*1000) {
            int ch = getch();
            if(ch != ERR) {
                if(ch == 'q') { quit = true; break; }
                else if(ch == 's') { sort_by_cpu = !sort_by_cpu; }
                else if(ch == KEY_UP) { highlight = max(0, highlight-1); }
                else if(ch == KEY_DOWN) { highlight = min((int)procs.size()-1, highlight+1); }
                else if(ch == '+') { refresh_seconds = max(1, refresh_seconds-1); }
                else if(ch == '-') { refresh_seconds = refresh_seconds+1; }
                else if(ch == 'k') {
                    if(highlight >=0 && highlight < (int)procs.size()) {
                        int pid_to_kill = procs[highlight].pid;
                        int r = kill(pid_to_kill, SIGTERM);
                        if(r != 0) {
                            mvprintw(rows-2, 0, "Failed to kill %d (permission or vanished)", pid_to_kill);
                        } else {
                            mvprintw(rows-2, 0, "Sent SIGTERM to %d", pid_to_kill);
                        }
                        refresh();
                        napms(500);
                    }
                }
            }
            if(quit) break;
            napms(step_ms);
            slept += step_ms;
        }

        prev_cpu = cur_cpu;
        if(quit) break;
    }

    endwin();
    return 0;
}
