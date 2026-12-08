#include "plugin_factory.h"
#include "diagnostic_worker.h"
#include "diagnostic_gateway.h"
#include <stdio.h>
#include <sys/wait.h>

namespace {
const unsigned kFlapPoll = 0x45584650u;
const unsigned kFlapClear = 0x45584643u;
const char kFlapWorker[] = "/var/opt/hmi/data/ID5/Plugins/ExhaustFlap/exhaust-flap-worker-qnx";
}

class ExhaustFlap : public bmw::PluginApp {
    pid_t child_;
    int pipe_;
    unsigned generation_;
    char result_[128];
    size_t used_;

    void status(const char* value) { updateModel(51u,bmw::BasicString<char>(value)); }
    void tiles(const char* selected) {
        updateModel(66u,bmw::ImageID(!strcmp(selected,"Confirmed: Exhaust open") ? 56201u : 56200u));
        updateModel(67u,bmw::ImageID(!strcmp(selected,"Confirmed: Exhaust auto") ? 56203u : 56202u));
        updateModel(68u,bmw::ImageID(!strcmp(selected,"Confirmed: Exhaust closed") ? 56205u : 56204u));
    }
    void reap() {
        if (child_<=0) return;
        pid_t ended=waitpid(child_,0,WNOHANG);
        if (ended==child_ || (ended<0 && errno==ECHILD)) child_=-1;
    }
    void stopWorker() {
        ++generation_;
        if (pipe_>=0) { close(pipe_); pipe_=-1; }
        reap();
        if (child_>0) kill(child_,SIGTERM);
    }
    void postEvent(unsigned key,unsigned delay) {
        bmw::Parcel data;
        data.writeUInt32(key);
        data.writeUInt32(generation_);
        post(bmw::Message(0x40000003u,data),delay);
    }
    bool selectFlap(unsigned value) {
        reap();
        if (pipe_>=0 || child_>0) return true;
        ++generation_;
        int channel[2];
        if (pipe(channel)<0) { status("Could not start exhaust flap request"); return true; }
        char argument[]={static_cast<char>('0'+value),0};
        const DiagnosticGateway gateway("/var/opt/hmi/data/ID5/Plugins/ExhaustFlap/gateway-ip.txt");
        const char* args[]={kFlapWorker,"--host",gateway.host(),"--flap",argument,0};
        if (fcntl(channel[0],F_SETFL,O_NONBLOCK)>=0 &&
            fcntl(channel[0],F_SETFD,FD_CLOEXEC)>=0 && fcntl(channel[1],F_SETFD,FD_CLOEXEC)>=0)
            child_=launch(args,channel[1]);
        close(channel[1]);
        if (child_<0) {
            close(channel[0]);
            status("Could not start exhaust flap request");
            return true;
        }
        pipe_=channel[0];
        used_=0;
        status("Sending exhaust flap request...");
        postEvent(kFlapPoll,100u);
        return true;
    }
    template <unsigned Value> bool select(const bmw::Parcel&) { return selectFlap(Value); }

public:
    ExhaustFlap(bmw::IDispatcher& d,bmw::BasicString<char> name,unsigned maj,unsigned min,
                bmw::RHMIInterfaceVersion version,const bmw::Bundle& cfg,const bmw::Bundle& res)
        : PluginApp(d,name,maj,min,version,cfg,res),child_(-1),pipe_(-1),generation_(0),used_(0) {}
    virtual ~ExhaustFlap() { stopWorker(); }
    virtual bool onFinalize() { stopWorker(); return true; }
    virtual bool onInit() {
        stopWorker();
        typedef bmw::Delegate<bool,const bmw::Parcel&> Action;
        Action action;
        action.m_obj=this;
        action.m_exec=&Action::execImpl<ExhaustFlap,&ExhaustFlap::select<0> >;
        addHandler(25u,action);
        action.m_exec=&Action::execImpl<ExhaustFlap,&ExhaustFlap::select<1> >;
        addHandler(26u,action);
        action.m_exec=&Action::execImpl<ExhaustFlap,&ExhaustFlap::select<2> >;
        addHandler(27u,action);
        status("");
        tiles("");
        return true;
    }
    virtual bool invokeDataUpdate(unsigned key,const bmw::Parcel& data) {
        if (key!=kFlapPoll && key!=kFlapClear) return PluginApp::invokeDataUpdate(key,data);
        unsigned generation;
        if (!data.readUInt32(generation)) return false;
        if (generation!=generation_) return true;
        if (key==kFlapClear) { status(""); return true; }
        if (pipe_>=0) {
            ssize_t n=read(pipe_,result_+used_,sizeof result_-1-used_);
            if (n>0) used_+=static_cast<size_t>(n);
            else if (n==0 || (errno!=EINTR && errno!=EAGAIN && errno!=EWOULDBLOCK)) {
                close(pipe_);
                pipe_=-1;
                while (used_ && (result_[used_-1]=='\n' || result_[used_-1]=='\r')) --used_;
                result_[used_]=0;
                if (!strncmp(result_,"Confirmed: Exhaust ",19)) tiles(result_);
                status(used_ ? result_ : "No result received from the diagnostic worker.");
                if (!strncmp(result_,"Confirmed: ",11)) postEvent(kFlapClear,3500u);
            }
        }
        reap();
        if (pipe_>=0 || child_>0) postEvent(kFlapPoll,100u);
        return true;
    }
};

extern "C" {
PluginAppInfo pluginAppInfo={1,"ExhaustFlap","owner-development",1,
                            create_app<ExhaustFlap>,destroy_app};
}
