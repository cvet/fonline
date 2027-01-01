"""Tests for the fate of callbacks in the entity-lifetime audit: what a callee does with a lambda follows from its body."""

from __future__ import annotations

import sys

import pytest

from test_native_source_audit_entity_lifetime import tooling  # noqa: F401
from test_native_source_audit_entity_locks import LOCK_RULES, LOCKS_HEADER, find_by_case


# Factories that are methods, containers that build an element out of what they get, and a map whose insertions lead to the new place;
# an iterator is an object, as in every real library
LIBRARY = r'''
template<typename T> struct unique_ptr { T* operator->() const { return _value; } T* _value; };
class safe_alloc
{
public:
    template<typename T, typename... Args> static unique_ptr<T> make_unique(Args&&... args) { return {new T {args...}}; }
};
template<typename T> struct small_vector { T& operator[](int index) const; template<typename... Args> T& emplace_back(Args&&... args) { return *new T {args...}; } };
template<typename T> struct list_iterator { T* operator->() const; bool operator==(const list_iterator& other) const; };
template<typename T> struct list_const_iterator { list_const_iterator(const list_iterator<T>& other); const T* operator->() const; };
template<typename Key, typename Value> struct map
{
    using iterator = list_iterator<pair<Key, Value>>;
    using const_iterator = list_const_iterator<pair<Key, Value>>;
    iterator begin() const;
    iterator end() const;
    iterator find(Key key) const;
    pair<iterator, iterator> equal_range(Key key) const;
    template<typename... Args> pair<iterator, bool> emplace(Args&&... args);
    pair<iterator, bool> insert(pair<Key, Value> entry);
    pair<iterator, bool> insert_or_assign(Key key, Value value);
    pair<iterator, bool> try_emplace(Key key);
    iterator emplace_hint(const_iterator place, Key key, Value value);
    iterator erase(const_iterator place);
    Value& operator[](Key key);
};
template<typename T> struct tuple { template<typename U> explicit tuple(U&& value) : _value {value} { } T _value; };
struct _Fill_fn { template<typename Range, typename Value> void operator()(Range&& range, const Value& value) const { for (auto& item : range) { item = value; } } };
inline constexpr _Fill_fn fill {};
template<typename T, typename Order> struct set { set() : _order {} { } explicit set(const Order& order) : _order {order} { } void insert(const T& value) { _order(value, value); } Order _order; };
template<typename Place, typename Order> Place max_element(Place first, Place last, Order order) { return order(*first, *last) ? last : first; }
template<typename Place, typename T, typename Sum> T accumulate(Place first, Place last, T start, Sum sum) { return sum(start, *first); }
'''

HEADER = LOCKS_HEADER + r'''
struct Task
{
    int Order {};
    FO_LTA_NO_SCRIPTS function<void()> Body {};
};
class Queue
{
public:
    explicit Queue(function<void()> idle) : _idle {idle} { }
    void Add(function<void()> job) { _job = job; }
    void Submit(Task task) { _job = task.Body; }
    void Run(FO_LTA_NO_SCRIPTS const function<void()>& job) { job(); }
    void RunTask(const Task& task) { task.Body(); }
    void RunIdle() { _idle(); }
    void PostIdle() { Post(_idle); }
    FO_LTA_NO_SCRIPTS function<void()> _idle {};
    FO_LTA_NO_SCRIPTS function<void()> _job {};
};
class Finisher
{
public:
    explicit Finisher(function<void()> last) : _last {last} { }
    ~Finisher() { _last(); }
    FO_LTA_NO_SCRIPTS function<void()> _last {};
};
class Desk
{
public:
    void Set(int key, function<void(Finisher&)> job) { _jobs.emplace(key, job); }
    void SetNested(int key, function<void(const function<void(Finisher&)>&)> job) { _nested.emplace(key, job); }
    void SetLast(function<void()> job) { _ends.emplace_back(job); }
    unordered_map<int, function<void(Finisher&)>> _jobs {};
    unordered_map<int, function<void(const function<void(Finisher&)>&)>> _nested {};
    vector<Finisher> _ends {};
};
class Search
{
public:
    explicit Search(Task& task) : _task {&task}, _step {[this]() { _task->Body(); }} { }
    void Go() { _step(); }
    ptr<Task> _task;
    FO_LTA_NO_SCRIPTS function<void()> _step {};
};
struct Link
{
    FO_LTA_NO_SCRIPTS function<void()> Body {};
    ptr<Link> Next;
};
class Chain
{
public:
    explicit Chain(ptr<Link> first) : _first {first} { }
    void Run() { for (ptr<Link> link {_first}; link->Body; link = link->Next) { link->Body(); } }
    void PostLast() { ptr<Link> link {_first}; while (link->Next->Body) { link = link->Next; } Post(link->Body); }
    ptr<Link> _first;
};
class Shelf
{
public:
    void Put(function<void()> job) { _job.store(job); }
    void Run() { function<void()> job {_job.load()}; job(); }
    FO_LTA_NO_SCRIPTS atomic<function<void()>> _job {};
};
class Book
{
public:
    void Put(int key, function<void()> job) { auto [it, inserted] {_jobs.try_emplace(key)}; it->second = job; }
    void PutLast(function<void()> job) { auto& last {_ends.emplace_back()}; last = job; }
    static auto PlaceIn(map<int, function<void()>>& jobs) { return jobs.try_emplace(1).first; }
    map<int, function<void()>> _jobs {};
    vector<function<void()>> _ends {};
};
class Pool
{
public:
    void Submit(function<void()> job) { auto it {_jobs.begin()}; _jobs.emplace_hint(it, 1, job); }
    void RunAndSubmit(FO_LTA_NO_SCRIPTS const function<void()>& job) { job(); Submit(job); }
    map<int, function<void()>> _jobs {};
};
class Starter
{
public:
    Starter(FO_LTA_NO_SCRIPTS const function<void()>& first) { first(); }
};
class Keeper
{
public:
    Keeper(function<void()> last) : _last {last} { }
    function<void()> _last {};
};
void Unknown(function<void()> callback);
static void ForItem(ptr<Critter> cr, FO_LTA_NO_SCRIPTS const function<void(ptr<Item>)>& callback) { if (auto item {cr->GetItem()}) { callback(item.take_not_null()); } }
static void ForItemLater(ptr<Critter> cr, FO_LTA_NO_SCRIPTS const function<void(ptr<Item>)>& callback) { ForItem(cr, callback); }
'''

UPDATE = "[self]() { self->Update(); }"
UPDATE_ITEM = "[&item]() { item->Use(); }"
ITEM = "nptr<Item> item {self->GetItem()}; if (!item) { return; }"
SCRIPTS = "Scripts(); if (item->IsDestroyed()) { return; }"  # They may take the item away from the critter that covers it
LATER = "captured by a callback that runs later"
TAKEN = "Scripts at line"
MARK = "is FO_DEFERRED, but the call that gets it runs it"
# A callback that nobody seems to get is read like one that runs later, so only one that runs at once as well shows that its place is known
UPDATE_NOW = f"auto update {{{UPDATE}}}; update();"
BY_VALUE = "[](ptr<Critter> one, ptr<Critter> two) { return one->GetValue() > 5; }"
JOBS = "map<int, function<void()>>"
EMPTY = "function<void()> {}"
PLACES = {
    "emplace": "auto [it, inserted] {jobs.emplace(1, nullptr)};",
    "insert": f"auto [it, inserted] {{jobs.insert(pair<int, function<void()>> {{1, {EMPTY}}})}};",
    "insert_or_assign": f"auto [it, inserted] {{jobs.insert_or_assign(1, {EMPTY})}};",
    "try_emplace": "auto [it, inserted] {jobs.try_emplace(1)};",
    "emplace_hint": f"auto it {{jobs.emplace_hint(jobs.begin(), 1, {EMPTY})}};",
    "named_iterator": "auto it {jobs.try_emplace(1).first};",
    "copied_iterator": "const auto made {jobs.try_emplace(1)}; auto place {made.first}; auto it {place};",
    "later_iterator": f"{JOBS}::iterator it {{}}; it = jobs.try_emplace(1).first;",
    "asked_iterator": "auto it {jobs.find(1)}; if (it == jobs.end()) { it = jobs.try_emplace(1).first; }",
    "range": "auto [it, end] {jobs.equal_range(1)};",
    "one_of_two_iterators": "auto it {flag ? jobs.begin() : jobs.find(1)};",
    "iterator_of_function": "auto it {Book::PlaceIn(jobs)};",
}

# Name of the case, functions of its file, text that the only expected finding must contain (empty for a clean file)
CASES = [
    # The callee keeps it, whatever the mark says
    ("kept", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Post({UPDATE}); }}", LATER),
    ("kept_by_helper", f"static void Later(function<void()> callback) {{ Post(callback); }}\nFO_SCRIPT_API void Job(ptr<Map> self) {{ Later({UPDATE}); }}", LATER),
    ("kept_in_field", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ queue.Add({UPDATE}); }}", LATER),
    ("kept_by_constructor", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Queue queue {{{UPDATE}}}; }}", LATER),
    ("kept_in_record", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ queue.Submit(Task {{1, {UPDATE}}}); }}", LATER),
    ("kept_in_record_field", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ Task task {{}}; task.Body = {UPDATE}; queue.Submit(task); }}", LATER),
    ("kept_in_named_field", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ queue.Submit(Task {{.Body = {UPDATE}}}); }}", LATER),
    ("kept_variable", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ auto update {{{UPDATE}}}; Post(update); }}", LATER),
    ("kept_in_another", f"static void Wrap(function<void()> callback) {{ Post([callback]() {{ callback(); }}); }}\nFO_SCRIPT_API void Job(ptr<Map> self) {{ Wrap({UPDATE}); }}", LATER),
    ("kept_by_local_lambda", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ auto keep {{[](function<void()> callback) {{ Post(callback); }}}}; keep({UPDATE}); }}", LATER),
    ("returned", f"function<void()> Job(ptr<Map> map) {{ return [map]() {{ map->Update(); }}; }}", LATER),
    ("unknown_callee", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Unknown({UPDATE}); }}", LATER),
    ("run_and_kept", f"static void Both(FO_LTA_NO_SCRIPTS const function<void()>& callback) {{ callback(); Post(callback); }}\nFO_SCRIPT_API void Job(ptr<Map> self) {{ Both({UPDATE}); }}", LATER),
    # The callee runs it at once, so the locks of the caller still hold
    ("run", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ queue.Run({UPDATE}); }}", ""),
    ("run_by_helper", f"static void Now(FO_LTA_NO_SCRIPTS const function<void()>& callback, Queue& queue) {{ queue.Run(callback); }}\nFO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ Now({UPDATE}, queue); }}", ""),
    ("run_in_record", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ queue.RunTask(Task {{1, {UPDATE}}}); }}", ""),
    ("run_in_named_field", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ queue.RunTask(Task {{.Body = {UPDATE}}}); }}", ""),
    ("run_in_record_variable", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ Task task {{1, {UPDATE}}}; queue.RunTask(task); }}", ""),
    ("run_from_list", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ unordered_map<int, function<void()>> jobs {{}}; jobs.emplace(1, {UPDATE}); for (const auto& job : jobs) {{ queue.Run(job.second); }} }}", ""),
    ("run_in_another", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ auto update {{{UPDATE}}}; queue.Run([update]() {{ update(); }}); }}", ""),
    ("run_by_guard", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ scope_exit done {{{UPDATE}}}; }}", ""),
    ("run_by_iterator", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ unordered_map<int, function<void()>> jobs {{}}; jobs.emplace(1, {UPDATE}); auto it {{jobs.find(1)}}; queue.Run(it->second); }}", ""),
    ("kept_by_iterator", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ unordered_map<int, function<void()>> jobs {{}}; jobs.emplace(1, {UPDATE}); auto it {{jobs.find(1)}}; Post(it->second); }}", LATER),
    ("kept_after_swap", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ vector<function<void()>> jobs {{}}; vector<function<void()>> others {{}}; jobs.emplace_back({UPDATE}); others.swap(jobs); Post(others[0]); }}", LATER),
    # An insertion leads to a place in the container, so what is put there stays for as long as the container
    ("kept_by_insertion", f"FO_SCRIPT_API void Job(ptr<Map> self, Book& book) {{ {UPDATE_NOW} book.Put(1, update); }}", LATER),
    ("kept_by_insertion_into_own", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Book book {{}}; {UPDATE_NOW} book.Put(1, update); }}", ""),
    ("kept_in_last_element", f"FO_SCRIPT_API void Job(ptr<Map> self, Book& book) {{ {UPDATE_NOW} book.PutLast(update); }}", LATER),
    ("kept_in_last_element_of_own", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Book book {{}}; {UPDATE_NOW} book.PutLast(update); }}", ""),
    *((f"kept_by_{name}", f"FO_SCRIPT_API void Job(ptr<Map> self, {JOBS}& jobs, bool flag) {{ {UPDATE_NOW} {place} it->second = update; }}", LATER) for name, place in PLACES.items()),
    *((f"kept_in_own_by_{name}", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ {JOBS} jobs {{}}; {UPDATE_NOW} {PLACES[name]} it->second = update; }}", "")
      for name in ("try_emplace", "named_iterator", "copied_iterator", "later_iterator", "asked_iterator", "range")),
    # An iterator that may lead into another container is not one into an own container any more
    ("kept_by_iterator_of_another", f"FO_SCRIPT_API void Job(ptr<Map> self, {JOBS}& jobs) {{ {JOBS} own {{}}; {UPDATE_NOW} auto it {{own.begin()}}; it = jobs.begin(); it->second = update; }}", LATER),
    # An algorithm that writes keeps what it gets
    ("kept_by_algorithm", f"FO_SCRIPT_API void Job(ptr<Map> self, vector<function<void()>>& jobs) {{ {UPDATE_NOW} fill(jobs, update); }}", LATER),
    ("kept_in_own_by_algorithm", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ vector<function<void()>> jobs {{}}; {UPDATE_NOW} fill(jobs, update); }}", ""),
    ("kept_in_list_by_insertion", "FO_SCRIPT_API void Job(ptr<Map> self, map<int, vector<function<void()>>>& jobs) { "
     f"{UPDATE_NOW} {PLACES['try_emplace']} it->second.emplace_back(update); }}", LATER),
    # A search asks its callback before it returns, and a container asks its order in whatever is done with it
    ("run_by_search", "FO_SCRIPT_API void Job(ptr<Map> self, vector<int>& list) { max_element(list.begin(), list.end(), [self](int one, int two) { self->Update(); return one < two; }); }", ""),
    ("run_by_sum", "FO_SCRIPT_API int Job(ptr<Map> self, vector<int>& list) { return accumulate(list.begin(), list.end(), 0, [self](int sum, int number) { return sum + number + self->GetValue(); }); }", ""),
    ("search_among_others", f"FO_SCRIPT_API void Job(ptr<Map> self, vector<ptr<Critter>>& all) {{ max_element(all.begin(), all.end(), {BY_VALUE}); }}", "a script may call it without the lock of all, which Entity::GetValue needs"),
    ("order_of_others", f"FO_SCRIPT_API void Job(ptr<Map> self, vector<ptr<Critter>>& all) {{ auto order {{{BY_VALUE}}}; set<ptr<Critter>, decltype(order)> sorted {{order}}; for (ptr<Critter> cr : all) {{ sorted.insert(cr); }} }}", "one is used by Entity::GetValue, but it has no proved cover (an argument of a callback)"),
    ("order_of_numbers", "FO_SCRIPT_API void Job(ptr<Map> self, vector<int>& list) { auto order {[](int one, int two) { return two < one; }}; set<int, decltype(order)> sorted {order}; for (int number : list) { sorted.insert(number); } self->Update(); }", ""),
    # Nobody knows how long the container stays and who asks it then
    ("order_with_entity_at_hand", "FO_SCRIPT_API void Job(ptr<Map> self, vector<int>& list) { auto order {[self](int one, int two) { return one + self->GetValue() < two; }}; set<int, decltype(order)> sorted {order}; for (int number : list) { sorted.insert(number); } }", LATER),
    ("order_with_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self, vector<int>& list) {{ {ITEM} auto order {{[](int one, int two) {{ Scripts(); return one < two; }}}}; set<int, decltype(order)> sorted {{order}}; for (int number : list) {{ sorted.insert(number); }} item->Use(); }}", TAKEN),
    ("run_after_insertion", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ FO_LTA_NO_SCRIPTS {JOBS} jobs {{}}; jobs.try_emplace(1).first->second = {UPDATE}; jobs[1](); }}", ""),
    ("run_after_insertion_by_names", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ FO_LTA_NO_SCRIPTS {JOBS} jobs {{}}; {PLACES['try_emplace']} it->second = {UPDATE}; jobs[1](); }}", ""),
    ("run_after_insertion_and_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} FO_LTA_NO_SCRIPTS {JOBS} jobs {{}}; {PLACES['try_emplace']} it->second = {UPDATE_ITEM}; {SCRIPTS} jobs[1](); }}", TAKEN),
    ("kept_after_insertion", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ {JOBS} jobs {{}}; {UPDATE_NOW} jobs.try_emplace(1).first->second = update; Post(jobs[1]); }}", LATER),
    # A factory gives its arguments to the constructor of the new object, or to those of the parts that it fills
    ("run_by_new_object", f"unique_ptr<Starter> Job(ptr<Map> self) {{ return safe_alloc::make_unique<Starter>({UPDATE}); }}", ""),
    ("run_by_new_object_after_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} {SCRIPTS} auto made {{safe_alloc::make_unique<Starter>({UPDATE_ITEM})}}; }}",
     f"but it may have lost its cover ({TAKEN}"),
    ("kept_by_new_object", f"unique_ptr<Keeper> Job(ptr<Map> self) {{ return safe_alloc::make_unique<Keeper>({UPDATE}); }}", LATER),
    ("run_by_new_heir", "class StartHeir : public Starter { public: using Starter::Starter; };\n"
     f"unique_ptr<StartHeir> Job(ptr<Map> self) {{ return safe_alloc::make_unique<StartHeir>({UPDATE}); }}", ""),
    ("kept_by_new_heir", "class KeepHeir : public Keeper { public: using Keeper::Keeper; };\n"
     f"unique_ptr<KeepHeir> Job(ptr<Map> self) {{ return safe_alloc::make_unique<KeepHeir>({UPDATE}); }}", LATER),
    ("run_by_part_of_new_object", "struct StartOrder { int Number; Starter Part; };\n"
     f"unique_ptr<StartOrder> Job(ptr<Map> self) {{ function<void()> update {{{UPDATE}}}; return safe_alloc::make_unique<StartOrder>(1, update); }}", ""),
    ("kept_by_part_of_new_object", "struct KeepOrder { int Number; Keeper Part; };\n"
     f"unique_ptr<KeepOrder> Job(ptr<Map> self) {{ function<void()> update {{{UPDATE}}}; return safe_alloc::make_unique<KeepOrder>(1, update); }}", LATER),
    # Only the body of the factory names a constructor of an instance, and it does the same as that of any other class
    ("run_by_new_instance", "template<typename T> class StartAny { public: StartAny(FO_LTA_NO_SCRIPTS const function<void()>& first, T) { first(); } };\n"
     f"unique_ptr<StartAny<int>> Job(ptr<Map> self) {{ return safe_alloc::make_unique<StartAny<int>>({UPDATE}, 1); }}", ""),
    ("kept_by_new_instance", "template<typename T> class KeepAny { public: KeepAny(function<void()> last, T) : _last {last} { } function<void()> _last {}; };\n"
     f"unique_ptr<KeepAny<int>> Job(ptr<Map> self) {{ return safe_alloc::make_unique<KeepAny<int>>({UPDATE}, 1); }}", LATER),
    ("scripts_of_new_instance", "template<typename T> class LoudAny { public: explicit LoudAny(T) { Scripts(); } };\n"
     f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} auto made {{safe_alloc::make_unique<LoudAny<int>>(1)}}; item->Use(); }}", "it may have lost its cover (make_unique at line 3)"),
    ("no_scripts_of_new_instance", "template<typename T> class CalmAny { public: explicit CalmAny(T) { } CalmAny(T, T) { Scripts(); } };\n"
     f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} auto made {{safe_alloc::make_unique<CalmAny<int>>(1)}}; item->Use(); }}", ""),
    ("scripts_of_new_instance_with_body_outside", "template<typename T> class LoudApart { public: explicit LoudApart(T count); };\ntemplate<typename T> LoudApart<T>::LoudApart(T count) { Scripts(); }\n"
     f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} auto made {{safe_alloc::make_unique<LoudApart<int>>(1)}}; item->Use(); }}", "it may have lost its cover (make_unique at line 4)"),
    ("scripts_of_new_nested", "class Rack { public: class Loud { public: explicit Loud(int) { Scripts(); } }; };\n"
     f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} auto made {{safe_alloc::make_unique<Rack::Loud>(1)}}; item->Use(); }}", "it may have lost its cover (make_unique at line 3)"),
    ("scripts_of_new_local", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} class LoudHere {{ public: explicit LoudHere(int) {{ Scripts(); }} }}; auto made {{safe_alloc::make_unique<LoudHere>(1)}}; item->Use(); }}", "it may have lost its cover (make_unique at line 2)"),
    ("scripts_of_new_element", "template<typename T> class LoudElement { public: explicit LoudElement(T) { Scripts(); } };\n"
     f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} small_vector<LoudElement<int>> all {{}}; all.emplace_back(1); item->Use(); }}", "it may have lost its cover (LoudElement at line 3)"),
    ("no_scripts_of_new_element", "template<typename T> class CalmElement { public: explicit CalmElement(T) { } CalmElement(T, T) { Scripts(); } };\n"
     f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} small_vector<CalmElement<int>> all {{}}; all.emplace_back(1); item->Use(); }}", ""),
    # A list of function objects runs nothing, whatever their arguments are
    ("in_list_by_signature", f"FO_SCRIPT_API void Job(ptr<Critter> self, Desk& desk) {{ {ITEM} desk.Set(1, [](Finisher&) {{ Scripts(); }}); item->Use(); }}", ""),
    ("in_list_by_nested_signature", f"FO_SCRIPT_API void Job(ptr<Critter> self, Desk& desk) {{ {ITEM} desk.SetNested(1, [](const function<void(Finisher&)>&) {{ Scripts(); }}); item->Use(); }}", ""),
    # Some libraries make the constant iterator of the place by a constructor, which runs nothing either
    ("run_and_kept_in_queue", f"FO_SCRIPT_API void Job(ptr<Map> self, Pool& pool) {{ pool.RunAndSubmit({UPDATE}); }}", LATER),
    ("in_queue_before_another", f"FO_SCRIPT_API void Job(ptr<Critter> self, Pool& pool) {{ {ITEM} pool.Submit([]() {{ Scripts(); }}); item->Use(); }}", ""),
    ("in_list_with_ending", f"FO_SCRIPT_API void Job(ptr<Critter> self, Desk& desk) {{ {ITEM} desk.SetLast([]() {{ Scripts(); }}); item->Use(); }}", TAKEN),
    ("run_after_swap", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ vector<function<void()>> jobs {{}}; vector<function<void()>> others {{}}; jobs.emplace_back({UPDATE}); others.swap(jobs); queue.Run(others[0]); }}", ""),
    # What a function gives to its callback has the cover that it has there, also when another function comes between
    ("given_item", "FO_SCRIPT_API void Job(ptr<Critter> self) { ForItem(self, [](ptr<Item> item) { item->Use(); }); }", ""),
    ("given_item_onward", "FO_SCRIPT_API void Job(ptr<Critter> self) { ForItemLater(self, [](ptr<Item> item) { item->Use(); }); }", ""),
    ("given_unlocked", "static void ForAny(ptr<Server> server, FO_LTA_NO_SCRIPTS const function<void(ptr<Critter>)>& callback) { if (auto cr {server->FindCritter(1)}) { callback(cr.take_not_null()); } }\n"
     "static void ForAnyLater(ptr<Server> server, FO_LTA_NO_SCRIPTS const function<void(ptr<Critter>)>& callback) { ForAny(server, callback); }\n"
     "void Job(ptr<Server> server) { ForAnyLater(server, [](ptr<Critter> cr) { cr->Move(); }); }", "what ForAnyLater passes"),
    # An object of the function goes away with it, so what the object holds runs inside the calls on the object
    ("object_runs", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Queue queue {{{UPDATE}}}; queue.RunIdle(); }}", ""),
    ("object_runs_after_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} Queue queue {{{UPDATE_ITEM}}}; {SCRIPTS} queue.RunIdle(); }}", TAKEN),
    ("object_runs_before_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} Queue queue {{{UPDATE_ITEM}}}; queue.RunIdle(); {SCRIPTS} }}", ""),
    ("object_gives_away", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Queue queue {{{UPDATE}}}; queue.PostIdle(); }}", LATER),
    ("object_ends", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Finisher last {{{UPDATE}}}; }}", ""),
    ("object_ends_after_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} Finisher last {{{UPDATE_ITEM}}}; {SCRIPTS} }}", TAKEN),
    ("object_without_name", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Queue {{{UPDATE}}}.RunIdle(); }}", ""),
    ("object_without_name_ends", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Finisher {{{UPDATE}}}; }}", ""),
    ("object_of_reference", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Task task {{1, {UPDATE}}}; Search search {{task}}; search.Go(); }}", ""),
    ("object_of_reference_after_scripts", f"FO_SCRIPT_API void Job(ptr<Critter> self) {{ {ITEM} Task task {{1, {UPDATE_ITEM}}}; Search search {{task}}; {SCRIPTS} search.Go(); }}", TAKEN),
    ("object_filled", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Queue queue {{[]() {{ }}}}; queue._idle = {UPDATE}; queue.RunIdle(); }}", ""),
    ("object_copied", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Queue queue {{{UPDATE}}}; Queue copy {{queue}}; copy.PostIdle(); }}", LATER),
    ("object_captured", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Queue queue {{{UPDATE}}}; Post([queue]() mutable {{ queue.RunIdle(); }}); }}", LATER),
    ("object_atomic", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Shelf shelf {{}}; shelf.Put({UPDATE}); shelf.Run(); }}", ""),
    ("object_chain", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Link link {{{UPDATE}, ptr<Link> {{nullptr}}}}; Chain chain {{&link}}; chain.Run(); }}", ""),
    # Whoever else knows the object may run it at any time
    ("object_atomic_of_caller", f"FO_SCRIPT_API void Job(ptr<Map> self, Shelf& shelf) {{ shelf.Put({UPDATE}); }}", LATER),
    ("object_chain_gives_away", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Link link {{{UPDATE}, ptr<Link> {{nullptr}}}}; Chain chain {{&link}}; chain.PostLast(); }}", LATER),
    ("object_with_ending_in_list", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ vector<Finisher> ends {{}}; Finisher last {{{UPDATE}}}; ends.emplace_back(last); }}", LATER),
    ("object_returned", f"Queue Job(ptr<Map> self) {{ Queue queue {{{UPDATE}}}; return queue; }}", LATER),
    ("object_static", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ static Queue queue {{[]() {{ }}}}; queue.Add({UPDATE}); }}", LATER),
    ("object_of_caller", f"static Queue& Pick(Queue& queue) {{ return queue; }}\nFO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ Pick(queue).Add({UPDATE}); }}", LATER),
    ("object_by_name", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ Queue& other = queue; other.Add({UPDATE}); }}", LATER),
    ("object_by_pointer", f"FO_SCRIPT_API void Job(ptr<Map> self, ptr<Queue> queue) {{ queue->Add({UPDATE}); }}", LATER),
    ("object_in_list", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ vector<Finisher> ends {{}}; ends.emplace_back({UPDATE}); }}", LATER),
    ("object_unpacked", f"FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) {{ Task task {{1, {UPDATE}}}; const auto [order, body] {{task}}; queue.Add(body); }}", LATER),
    # A mark that says the opposite
    ("mark", f"FO_SCRIPT_API void Job(ptr<Map> self) {{ Post([self]() FO_DEFERRED {{ self->Update(); }}); }}", LATER),
    ("mark_lies", "FO_SCRIPT_API void Job(ptr<Map> self, Queue& queue) { queue.Run([self]() FO_DEFERRED { self->Update(); }); }", MARK),
    ("mark_unseen", "void Job() { Unknown([]() FO_DEFERRED { }); }", ""),
    # A lambda that no function creates is read like one that is kept for later
    ("outside", "struct Timer { function<void()> Tick {[]() { }}; };", ""),
    ("outside_uses", "nptr<Critter> Best();\nstruct TimerOfBest { function<void()> Tick {[]() { Best()->Move(); }}; };", "has no proved cover"),
]

# What an insertion gives back is a place in the container, so whatever gets there has to keep the promise of the container
PROMISES = LOCKS_HEADER + r'''
class Drawer
{
public:
    FO_LTA_NO_SCRIPTS map<int, function<void()>> Quiet {};
    FO_LTA_NO_SCRIPTS vector<function<void()>> Row {};
    map<int, function<void()>> Any {};
};
'''
FILL = "static void {name}(function<void()>& place, function<void()>& given) {{ place = given; }}\n"
ERRAND = "struct {name} {{ int Order {{}}; FO_LTA_NO_SCRIPTS function<void()> Body {{}}; }};\n"
CHANGER = "class {name} {{ public: explicit {name}(function<void()>& body) {{ body = []() {{ Scripts(); }}; }} }};\n"
PROMISE_CASES = [
    ("insertion", "void Job(Drawer& drawer, function<void()>& given) { drawer.Quiet.try_emplace(1).first->second = given; }", "second is FO_LTA_NO_SCRIPTS, but the callback given to it can run scripts"),
    ("insertion_of_quiet", "void Job(Drawer& drawer) { drawer.Quiet.try_emplace(1).first->second = []() { }; }", ""),
    ("insertion_without_promise", "void Job(Drawer& drawer, function<void()>& given) { drawer.Any.try_emplace(1).first->second = given; }", ""),
    ("insertion_by_name", "void Job(Drawer& drawer, function<void()>& given) { auto& place {drawer.Quiet.try_emplace(1).first->second}; place = given; }", "place is FO_LTA_NO_SCRIPTS, but"),
    ("insertion_of_quiet_by_name", "void Job(Drawer& drawer) { auto& place {drawer.Quiet.try_emplace(1).first->second}; place = []() { }; place(); }", ""),
    ("insertion_as_argument", f"{FILL.format(name='FillNew')}void Job(Drawer& drawer, function<void()>& given) {{ FillNew(drawer.Quiet.try_emplace(1).first->second, given); }}",
     "second is FO_LTA_NO_SCRIPTS, but FillNew may put any callback there"),
    ("insertion_into_one_of_two", "void Job(Drawer& drawer, function<void()>& given, bool flag) { (flag ? drawer.Any : drawer.Quiet).try_emplace(1).first->second = given; }", "Quiet is FO_LTA_NO_SCRIPTS, but"),
    ("one_of_two_insertions", "void Job(Drawer& drawer, function<void()>& given, bool flag) { (flag ? drawer.Any.try_emplace(1) : drawer.Quiet.try_emplace(1)).first->second = given; }", "Quiet is FO_LTA_NO_SCRIPTS, but"),
    ("last_element", "void Job(Drawer& drawer, function<void()>& given) { drawer.Row.emplace_back() = given; }", "Row is FO_LTA_NO_SCRIPTS, but"),
    ("last_element_of_quiet", "void Job(Drawer& drawer) { drawer.Row.emplace_back() = []() { }; }", ""),
    ("last_element_by_name", "void Job(Drawer& drawer, function<void()>& given) { auto& last {drawer.Row.emplace_back()}; last = given; }", "last is FO_LTA_NO_SCRIPTS, but"),
    ("last_element_of_quiet_by_name", "void Job(Drawer& drawer) { auto& last {drawer.Row.emplace_back()}; last = []() { }; last(); }", ""),
    ("last_element_as_argument", f"{FILL.format(name='FillLast')}void Job(Drawer& drawer, function<void()>& given) {{ FillLast(drawer.Row.emplace_back(), given); }}", "Row is FO_LTA_NO_SCRIPTS, but FillLast may put any callback there"),
    ("last_element_given_by_name", "void Job(FO_LTA_NO_SCRIPTS function<void()> body) { FO_LTA_NO_SCRIPTS small_vector<function<void()>> all {}; all.emplace_back(body); }",
     "body is FO_LTA_NO_SCRIPTS, and nothing tells what emplace_back puts there"),
    ("last_element_moved_there", "void Job(FO_LTA_NO_SCRIPTS function<void()> body) { FO_LTA_NO_SCRIPTS small_vector<function<void()>> all {}; all.emplace_back(move(body)); }", ""),
    # An iterator and the result of an insertion that end with the function are other names of the place
    ("names_of_insertion", "void Job(Drawer& drawer, function<void()>& given) { auto [it, inserted] {drawer.Quiet.try_emplace(1)}; it->second = given; }", "second is FO_LTA_NO_SCRIPTS, but the callback given to it can run scripts"),
    ("names_of_insertion_of_quiet", "void Job(Drawer& drawer) { auto [it, inserted] {drawer.Quiet.try_emplace(1)}; it->second = []() { }; it->second(); }", ""),
    ("names_of_insertion_without_promise", "void Job(Drawer& drawer, function<void()>& given) { auto [it, inserted] {drawer.Any.try_emplace(1)}; it->second = given; }", ""),
    ("result_of_insertion", "void Job(Drawer& drawer, function<void()>& given) { const auto made {drawer.Quiet.try_emplace(1)}; made.first->second = given; }", "second is FO_LTA_NO_SCRIPTS, but the callback given to it can run scripts"),
    ("result_of_insertion_of_quiet", "void Job(Drawer& drawer) { const auto made {drawer.Quiet.try_emplace(1)}; made.first->second = []() { }; }", ""),
    ("question_of_insertion", "void Job(Drawer& drawer) { const bool made {drawer.Quiet.try_emplace(1).second}; }", ""),
    ("found_place", "void Job(Drawer& drawer, function<void()>& given) { auto it {drawer.Quiet.find(1)}; it->second = given; }", "second is FO_LTA_NO_SCRIPTS, but"),
    ("found_place_run_and_left", "void Job(Drawer& drawer) { if (auto it {drawer.Quiet.find(1)}; it != drawer.Quiet.end()) { it->second(); drawer.Quiet.erase(it); } }", ""),
    ("found_or_new_place", "void Job(Drawer& drawer) { auto it {drawer.Quiet.find(1)}; if (it == drawer.Quiet.end()) { it = drawer.Quiet.try_emplace(1).first; } it->second = []() { }; }", ""),
    ("place_of_another", "void Job(Drawer& drawer) { auto it {drawer.Quiet.find(1)}; it = drawer.Any.begin(); }", "it is FO_LTA_NO_SCRIPTS, but"),
    ("place_as_argument", f"static void FillAt({JOBS}::iterator place, function<void()>& given) {{ place->second = given; }}\n"
     "void Job(Drawer& drawer, function<void()>& given) { auto it {drawer.Quiet.find(1)}; FillAt(it, given); }", "it is FO_LTA_NO_SCRIPTS, but FillAt may put any callback there"),
    ("place_as_argument_with_promise", f"static void EmptyAt(FO_LTA_NO_SCRIPTS {JOBS}::iterator place) {{ place->second = []() {{ }}; }}\n"
     "void Job(Drawer& drawer) { auto it {drawer.Quiet.find(1)}; EmptyAt(it); }", ""),
    # Whoever keeps the way may put any callback there later
    ("static_place", "void Job(Drawer& drawer) { static thread_local auto it {drawer.Quiet.find(1)}; }", "a way to change Quiet, which promises callbacks without scripts"),
    ("place_in_record", f"struct Way {{ {JOBS}::iterator Place; }};\nvoid Job(Drawer& drawer) {{ Way way {{drawer.Quiet.find(1)}}; }}", "a way to change Quiet"),
    ("place_in_array", f"void Job(Drawer& drawer) {{ {JOBS}::iterator all[1] {{drawer.Quiet.find(1)}}; }}", "a way to change Quiet"),
    # A factory and a list give their arguments to the fields of the new object, or to its constructor
    ("given_to_factory", ERRAND.format(name="Errand") + "void Job(FO_LTA_NO_SCRIPTS function<void()> body) { auto made {safe_alloc::make_unique<Errand>(1, body)}; }", ""),
    ("given_to_factory_without_promise", ERRAND.format(name="LoudErrand") + "void Job(function<void()> body) { auto made {safe_alloc::make_unique<LoudErrand>(1, body)}; }", "can run scripts"),
    ("given_from_record_to_factory", ERRAND.format(name="NextErrand") + "void Job() { NextErrand first {1, []() { }}; auto made {safe_alloc::make_unique<NextErrand>(2, first.Body)}; }", ""),
    ("changed_behind_factory", CHANGER.format(name="Changer") + "void Job(FO_LTA_NO_SCRIPTS function<void()> body) { auto made {safe_alloc::make_unique<Changer>(body)}; }", "body is FO_LTA_NO_SCRIPTS, and nothing tells what make_unique puts there"),
    ("given_to_list", ERRAND.format(name="ListedErrand") + "void Job(FO_LTA_NO_SCRIPTS function<void()> body) { small_vector<ListedErrand> all {}; all.emplace_back(1, body); }", ""),
    ("changed_behind_list", CHANGER.format(name="ListedChanger") + "void Job(FO_LTA_NO_SCRIPTS function<void()> body) { small_vector<ListedChanger> all {}; all.emplace_back(body); }", "body is FO_LTA_NO_SCRIPTS, but ListedChanger may put any callback there"),
    ("changed_inside_library", CHANGER.format(name="HeldChanger") + "void Job(FO_LTA_NO_SCRIPTS function<void()> body) { tuple<HeldChanger> made {body}; }", "body is FO_LTA_NO_SCRIPTS, and nothing tells what tuple puts there"),
    ("kept_inside_library", "class HeldKeeper { public: explicit HeldKeeper(const function<void()>& body) : _body {body} { } function<void()> _body {}; };\n"
     "void Job(FO_LTA_NO_SCRIPTS function<void()> body) { tuple<HeldKeeper> made {body}; }", ""),
    ("algorithm", "void Job(Drawer& drawer, function<void()>& given) { fill(drawer.Row, given); }", "nothing tells what fill puts there"),
]


@pytest.fixture(scope="module")
def callback_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-callbacks"), CASES, {*LOCK_RULES, "MisleadingDeferredMark", "LambdaOutsideFunction"}, HEADER, LIBRARY)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in CASES], ids=[case[0] for case in CASES])
def test_callback(callback_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in callback_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


@pytest.fixture(scope="module")
def promise_findings(tooling, tmp_path_factory) -> dict[str, list[dict[str, str]]]:  # noqa: F811
    return find_by_case(tmp_path_factory.mktemp("entity-promises"), PROMISE_CASES, {"ScriptsInNoScriptsCallback", "UnfollowedEntityCode"}, PROMISES, LIBRARY)


@pytest.mark.parametrize("name, expected", [(name, expected) for name, _body, expected in PROMISE_CASES], ids=[case[0] for case in PROMISE_CASES])
def test_place_with_promise(promise_findings, name: str, expected: str) -> None:
    messages = [row["message"] for row in promise_findings[name]]

    if expected:
        assert len(messages) == 1 and expected in messages[0], messages
    else:
        assert messages == []


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
