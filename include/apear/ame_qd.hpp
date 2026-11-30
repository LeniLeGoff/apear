#pragma once

#include "apear/ea.hpp"
#include <chrono>
#include <fstream>

namespace apear {

/**
 * @brief The Asynchronous Morpho Evolution algorithm.
 */
template<class ind_t, class morph_gen_t, class archive_t>
class AsyncMorphoEvolutionQD : public apear::EA<ind_t>
{
public:
    using IndPtr = std::shared_ptr<ind_t>;
    using GenPtr = std::shared_ptr<morph_gen_t>;
    using Ptr = std::unique_ptr<AsyncMorphoEvolutionQD>;
    using ConstPtr = std::unique_ptr<const AsyncMorphoEvolutionQD>;

    AsyncMorphoEvolutionQD() : apear::EA<ind_t>(){}
    AsyncMorphoEvolutionQD(const misc::RandNum::Ptr& rn, const settings::ParametersMapPtr& param) :
        apear::EA<ind_t>(rn,param)
    {}

    void init() override{
        int pop_size = settings::getParameter<settings::Integer>(this->_parameters,"#populationSize").value;
        this->_eval_queue.resize(pop_size);
        for(IndPtr& ind: this->_eval_queue){
            ind = std::make_shared<ind_t>(this->_rand_num,this->_parameters);
            ind->init();
            ind->random();
            ind->set_id(this->_highest_id++);
        }
    }

    template<typename... Targs>
    void init_archive(Targs... params){
        _parent_pool = archive_t(params...);
    }

    bool update() override{
        bool archive_updated = false;
        for(IndPtr& ind: this->_evaluated){
            if(ind->get_objectives()[0] == 0){
                IndPtr new_ind = std::make_shared<ind_t>(this->_rand_num,this->_parameters);
                new_ind->init();
                new_ind->random();
                new_ind->set_id(this->_highest_id++);
                this->_eval_queue.push_back(new_ind);
            }else{
                _nbr_eval++;
                std::ofstream ofs("/home/leni/add_solution_time.csv",std::ios::out | std::ios::app);
                if(!ofs)
                    std::cerr << "Unable to open add_solution_time.csv" << std::endl;
                auto start = std::chrono::steady_clock::now();
                archive_updated = _parent_pool.add_solution(ind) || archive_updated;
                auto end = std::chrono::steady_clock::now();
                auto elapsed = std::chrono::duration<double,std::milli>(end-start);
                std::cout << "Adding solution time " << elapsed.count() << " ms" << std::endl;
                ofs << _parent_pool.size() << "," << elapsed.count() << std::endl;
                ofs.close();
            }
        }
        this->_post_eval_op();


        if(archive_updated)
            _parent_pool.update();
        return true;
    }

    bool next_population_generation() override{
        _reproduction();

        return true;
    }

    bool is_finish() override{
        if(_nbr_eval >= settings::getParameter<settings::Integer>(this->_parameters,"#maxNbrEval").value)
            return true;
        return false;
    }

    const archive_t &get_parent_pool() const{return _parent_pool;}

private:
    archive_t _parent_pool;
    int _nbr_eval = 0;

    void _reproduction(){
        int pop_size = settings::getParameter<settings::Integer>(this->_parameters,"#populationSize").value;
        if(_nbr_eval < pop_size)
            return;
        if(_parent_pool.size() == 0)
            return;
        if(this->_eval_queue.size() >= static_cast<size_t>(pop_size))
            return;
        auto start = std::chrono::steady_clock::now();
        std::vector<IndPtr> parents(pop_size-this->_eval_queue.size());
        _parent_pool.select_solutions(pop_size-this->_eval_queue.size(),this->_rand_num,parents);
        for(IndPtr &parent: parents){
            GenPtr new_gene = std::dynamic_pointer_cast<morph_gen_t>(parent->get_morph_genome()->clone());
            new_gene->set_id(this->_highest_id++);
            new_gene->mutate();
            new_gene->set_parents_ids({parent->get_morph_genome()->id(),-1});


            //Add it to the population
            EmptyGenome::Ptr ctrl_genome = std::make_shared<EmptyGenome>();
            IndPtr ind = std::make_shared<ind_t>(new_gene,ctrl_genome);
            ind->set_parameters(this->_parameters);
            ind->set_rand_num(this->_rand_num);
            this->_eval_queue.push_back(ind);
            //-
        }

        auto end = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration<double,std::milli>(end-start);
        std::cout << "Reproduction time " << elapsed.count() << " ms" << std::endl;
        std::ofstream ofs("/home/leni/reproduction_time.csv",std::ios::out | std::ios::app);
        if(!ofs)
            std::cerr << "Unable to open reproduction_time.csv" << std::endl;
        ofs << parents.size() << "," << elapsed.count() << std::endl;
        ofs.close();
    }
};

}
