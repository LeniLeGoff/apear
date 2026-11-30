#pragma once

#include <vector>
#include <memory>
#include <tbb/tbb.h>
#include <thread>
#include "apear/misc/rand_num.hpp"
#include "apear/settings.hpp"
#include "apear/ea.hpp"
#include "apear/logging.hpp"

#include "apear/simulator.hpp"
#include "apear/environment.hpp"


namespace apear{

using hr_clock = std::chrono::high_resolution_clock;
using st_clock = std::chrono::steady_clock;

enum EvalOrder{
    FIFO = 0,
    FILO,
    RANDOM,
    FIFO_RANDOM
};

template<class ind_t, class sim_t>
class AsyncDealer
{
public:
    using EAPtr = std::unique_ptr<EA<ind_t>>;
    using IndPtr = std::shared_ptr<ind_t>;
    using EnvPtr = std::shared_ptr<Environment<sim_t>>;
    typedef std::unique_ptr<AsyncDealer> Ptr;
    typedef std::unique_ptr<const AsyncDealer> ConstPtr;

    AsyncDealer() = delete;
    AsyncDealer(const settings::ParametersMapPtr &param, const misc::RandNum::Ptr &rn) : _parameters(param), _rand_num(rn){}

    bool init(int nbr_sim = 1, bool headless = true){
        for(int i = 0; i < nbr_sim; i++){
            _simulators.push_back(sim_t(_parameters, _rand_num, headless));
        }
        _ind_vec.resize(nbr_sim);
        _start_times.resize(nbr_sim);
        sim_times.resize(nbr_sim);
        return true;
    }
    void run(){
        do{
            update_simulators();
        }while(update_ea());
    }
    void run_threaded_updates(){
        _ea_update_thread = std::thread([&]{
            while(update_ea());
            _run_finished = true;
        });
        _ea_update_thread.detach();
        while(!_run_finished)
            update_simulators();
    }
    void individuals_distribution(){
        for(size_t i = 0; i < _ind_vec.size(); i++){
            if(_eval_queue.empty() || _ind_vec[i] != nullptr)
                continue;
            int eval_order = settings::getParameter<settings::Integer>(_parameters,"#evaluationOrder").value;
            if(eval_order == EvalOrder::FILO){
                //First in Last out
                _ind_vec[i] = std::move(_eval_queue.back());
                _eval_queue.erase(_eval_queue.begin()+_eval_queue.size()-1);
            }
            else if(eval_order == EvalOrder::FIFO){
                //First in First out
                _ind_vec[i] = std::move(_eval_queue.front());
                _eval_queue.erase(_eval_queue.begin());
            }
        }
    }

    void update_simulators(){
        bool verbose = settings::getParameter<settings::Boolean>(_parameters,"#verbose").value;
        // float sim_duration = settings::getParameter<settings::Float>(_parameters,"#maxEvalTime").value;
        {//thread safe access to _eval_queue vector
            std::lock_guard<std::mutex> lock(_mutex);
            _eval_queue = _ea->eval_queue();
        }
        if(!_eval_queue.empty()){
            auto start = std::chrono::steady_clock::now();
            individuals_distribution();
            std::ofstream ofs("/home/leni/ind_distri_time.csv",std::ios::out | std::ios::app);
            if(!ofs)
                std::cerr << "Unable to open ind_distri_time.csv" << std::endl;
            auto end = std::chrono::steady_clock::now();
            auto elapsed = std::chrono::duration<double,std::milli>(end-start);
            std::cout << "ind distri time " << elapsed.count() << " ms" << std::endl;
            ofs << elapsed.count() << std::endl;
            ofs.close();
        }
        {//thread safe access to _eval_queue vector
            std::lock_guard<std::mutex> lock(_mutex);
            _ea->eval_queue() = _eval_queue;
        }

        tbb::global_control global(tbb::global_control::max_allowed_parallelism, _simulators.size()+1);
        arena.initialize(_simulators.size());
        //Update simulators
        // arena.execute([&]{
        // tbb::parallel_for(tbb::blocked_range<size_t>(0,_simulators.size()),
        //                   [&](tbb::blocked_range<size_t> r){
        //                       for(size_t sim_idx = r.begin(); sim_idx != r.end(); ++sim_idx)
        //                       {
        for(size_t sim_idx = 0; sim_idx < _simulators.size(); sim_idx++){
            if(_ind_vec[sim_idx] == nullptr)
                continue;
            sim_t &sim = _simulators[sim_idx];
            IndPtr &ind = _ind_vec[sim_idx];
            EnvPtr &env = _environments[sim_idx];
            if(sim.state() == sim_state_t::IDLE){
                if(verbose)
                    std::cout << "simulation " << sim_idx <<  " initializing" << std::endl;

                env->init(sim);
                _start_times[sim_idx] = std::chrono::steady_clock::now();
                sim_times[sim_idx] = sim.time();
                if(!sim.init(ind))
                    sim.stop();
            }
            if(sim.state() == sim_state_t::INITIALIZED){
                if(!sim.update_robot(ind) || //if update robot return false it means no controller.
                    !env->update(sim.time(),sim)){// or if env update return false it corresponds to an early stopping condition.
                    sim_times[sim_idx] = sim.time();
                    sim.stop();
                }else{
                    register_data(ind,sim);
                    // sleep(settings::getParameter<settings::Double>(_parameters,"#simTimeStep").value);
                    sim_times[sim_idx] = sim.time();
                    if(sim.step()){
                        // if(verbose)
                        // std::cout << "simulation " << sim_idx <<  " running" << std::endl;
                    }else{
                        if(verbose)
                            std::cerr << "simulation " << sim_idx << " stopped" << std::endl;
                    }
                }
            }
            if(sim.state() == sim_state_t::FINISHED){
                if(verbose)
                    std::cout << "simulation " << sim_idx <<  " finished" << std::endl;
                ind->set_objectives(env->fitness_function(sim));
                sim.set_state(sim_state_t::IDLE);
                if(verbose)
                    std::cout << "ind " << ind->get_morph_genome()->id()
                              << " as fitness " << ind->get_objectives()[0] << std::endl;
                assert(ind != nullptr);
                std::lock_guard<std::mutex> lock(_mutex);
                _evaluated.push_back(std::move(ind));
                std::ofstream ofs("/home/leni/sim_time.csv",std::ios::out | std::ios::app);
                if(!ofs)
                    std::cerr << "Unable to open add_solution_time.csv" << std::endl;
                auto end = std::chrono::steady_clock::now();
                auto elapsed = std::chrono::duration<double,std::milli>(end-_start_times[sim_idx]);
                std::cout << "Simulation time for sim " << sim_idx << " : " << elapsed.count() << " ms" << std::endl;
                ofs << sim_idx << "," << elapsed.count() << "," << sim_times[sim_idx] << std::endl;
                ofs.close();
            }
        }//for each simulators
        // });});//tbb::parallel
    }
    bool update_ea(){
        bool verbose = settings::getParameter<settings::Boolean>(_parameters,"#verbose").value;

        {//thread safe access to _evaluated vector
            std::lock_guard<std::mutex> lock(_mutex);
            _ea->evaluated() = _evaluated;
            _evaluated.clear();
        }

        _ea->update();

        if(!_ea->evaluated().empty()){
            auto start = std::chrono::steady_clock::now();
            save_logs();
            auto end = std::chrono::steady_clock::now();
            auto elapsed = std::chrono::duration<double,std::milli>(end-start);
            std::cout << "Logging  time " << elapsed.count() << " ms" << std::endl;
            std::ofstream ofs("/home/leni/logging_time.csv",std::ios::out | std::ios::app);
            if(!ofs)
                std::cerr << "Unable to open logging_time.csv" << std::endl;
            ofs << elapsed.count() << std::endl;
            ofs.close();
        }
        _ea->evaluated().clear();
        _ea->next_population_generation();
        if(_ea->is_finish()){
            if(verbose)
            {
                std::cout << "---------------------" << std::endl;
                std::cout << "Evolution is Finished" << std::endl;
                std::cout << "---------------------" << std::endl;
            }
            return false;
        }
        return true;
    }


    const settings::ParametersMapPtr &get_parameters(){return _parameters;}
    void set_parameters(const settings::ParametersMapPtr &param){_parameters = param;}
    const misc::RandNum::Ptr &get_rand_num(){return _rand_num;}
    void set_rand_num(const misc::RandNum::Ptr &rn){_rand_num = rn;}

    template<class env_t,typename... args_t>
    void set_environment(args_t... args){
        if(_simulators.empty()){
            std::cerr << "Asynch Dealer ERROR: please init the dealer before setting the environment" << std::endl;
            return;
        }
        for(size_t i = 0; i < _simulators.size(); i++)
            _environments.push_back(std::make_shared<env_t>(args...));
    }

    void set_ea(EAPtr &ea){
        ea.swap(_ea);
        _ea->init();
        _eval_queue = _ea->eval_queue();
    }

    void save_logs(){
        for(const auto &log : _logging_fcts){
            log->saveLog(_ea);
        }
    }

    void register_data(const IndPtr &ind,const sim_t &sim){
        for(const auto &log : _logging_fcts){
            log->register_data(ind,sim);
        }
    }
    void add_logging(const typename Logging<ind_t,sim_t>::Ptr &log){
        _logging_fcts.push_back(log);
    }

private:
    ///pointer to setting of EA
    settings::ParametersMapPtr _parameters;
    /// pointer to EA
    EAPtr _ea;
    /// pointer to random number generator of EA
    misc::RandNum::Ptr _rand_num;


    std::vector<typename Logging<ind_t,sim_t>::Ptr> _logging_fcts;
    int _population_size;
    bool _run_finished = false;
    std::vector<EnvPtr> _environments;
    std::vector<sim_t> _simulators;
    int _nbr_of_instances = 1;
    std::vector<IndPtr> _ind_vec;
    std::vector<IndPtr> _evaluated;
    std::vector<IndPtr> _eval_queue;

    std::vector<st_clock::time_point> _start_times;
    std::vector<double> sim_times;
    hr_clock::time_point _reference_time;
    hr_clock::time_point _start_eval_time;
    hr_clock::time_point _end_eval_time;

    hr_clock::time_point _start_overhead_time;
    hr_clock::time_point _end_overhead_time;

    std::mutex _mutex;

    bool _is_all_simulators_finished();
    const int _max_connection_trials = 3;

    tbb::task_arena arena;
    std::thread _simulators_thread;
    std::thread _ea_update_thread;
};

}//apear



