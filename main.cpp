#include <iostream>
#include <fstream>
#include <vector>
#include <string>
#include <cstdint>
#include <stdexcept>

using namespace std;

#include <chrono>
class Timer {
	chrono::system_clock::time_point start_time;
public:
	Timer() { start_time = chrono::system_clock::now(); }
	double elapsed() {
		auto now = chrono::system_clock::now();
		return chrono::duration_cast<chrono::microseconds>(now - start_time).count() / 1e3;
	}
};

enum class Op { VAR, NOT, AND, OR, XOR };

struct Node {
	Op op;
	char var;
	Node* left;
	Node* right;
	Node(Op o, char v = 0) : op(o), var(v), left(nullptr), right(nullptr) {}
	Node(Op o, Node* l, Node* r = nullptr) : op(o), var(0), left(l), right(r) {}
	~Node() {
		delete left;
		delete right;
	}
};

struct Clause {
	uint64_t pos[4];
	uint64_t neg[4];
	Clause() {
		for (int i = 0; i < 4; ++i) {
			pos[i] = 0;
			neg[i] = 0;
		}
	}
	void add_pos(int v) { pos[v >> 6] |= (1ULL << (v & 63)); }
	void add_neg(int v) { neg[v >> 6] |= (1ULL << (v & 63)); }
};

struct State {
	uint64_t val[4];
	uint64_t mask[4];
	State() {
		for (int i = 0; i < 4; ++i) {
			val[i] = 0;
			mask[i] = 0;
		}
	}
	void assign(int v, bool b) {
		mask[v >> 6] |= (1ULL << (v & 63));
		if (b) val[v >> 6] |= (1ULL << (v & 63));
		else val[v >> 6] &= ~(1ULL << (v & 63));
	}
	bool is_assigned(int v) const { return (mask[v >> 6] >> (v & 63)) & 1; }
	bool get_val(int v) const { return (val[v >> 6] >> (v & 63)) & 1; }
};

struct Rule {
	Node* left;
	Node* right;
	bool is_iff;
};

class Parser {
public:
	string clean_string(const string& s) {
		string res;
		for (char c : s) {
			if (c == '#') break;
			if (!isspace(c)) res += c;
		}
		return res;
	}

	Node* parse_primary(const string& s, size_t& i) {
		if (i >= s.size()) throw runtime_error("Unexpected end of formula");
		if (s[i] == '(') {
			i++;
			Node* n = parse_xor(s, i);
			if (i >= s.size() || s[i] != ')') {
				delete n;
				throw runtime_error("Missing closing parenthesis");
			}
			i++;
			return n;
		}
		if (s[i] == '!') {
			i++;
			Node* n = parse_primary(s, i);
			return new Node(Op::NOT, n);
		}
		if (s[i] >= 'A' && s[i] <= 'Z') {
			return new Node(Op::VAR, s[i++]);
		}
		throw runtime_error("Invalid character in formula");
	}

	Node* parse_and(const string& s, size_t& i) {
		Node* left = parse_primary(s, i);
		while (i < s.size() && s[i] == '+') {
			i++;
			Node* right = nullptr;
			try {
				right = parse_primary(s, i);
			} catch (...) {
				delete left;
				throw;
			}
			left = new Node(Op::AND, left, right);
		}
		return left;
	}

	Node* parse_or(const string& s, size_t& i) {
		Node* left = parse_and(s, i);
		while (i < s.size() && s[i] == '|') {
			i++;
			Node* right = nullptr;
			try {
				right = parse_and(s, i);
			} catch (...) {
				delete left;
				throw;
			}
			left = new Node(Op::OR, left, right);
		}
		return left;
	}

	Node* parse_xor(const string& s, size_t& i) {
		Node* left = parse_or(s, i);
		while (i < s.size() && s[i] == '^') {
			i++;
			Node* right = nullptr;
			try {
				right = parse_or(s, i);
			} catch (...) {
				delete left;
				throw;
			}
			left = new Node(Op::XOR, left, right);
		}
		return left;
	}

	Rule parse_rule(const string& s) {
		size_t pos = s.find("<=>");
		bool is_iff = (pos != string::npos);
		size_t op_len = is_iff ? 3 : 2;
		if (!is_iff) {
			pos = s.find("=>");
			if (pos == string::npos) throw runtime_error("Missing implication operator");
		}
		
		string l_str = s.substr(0, pos);
		string r_str = s.substr(pos + op_len);
		
		if (l_str.empty() || r_str.empty()) throw runtime_error("Empty side in rule");

		size_t i = 0, j = 0;
		Node* left = parse_xor(l_str, i);
		if (i != l_str.size()) {
			delete left;
			throw runtime_error("Trailing characters in LHS");
		}
		
		Node* right = nullptr;
		try {
			right = parse_xor(r_str, j);
			if (j != r_str.size()) throw runtime_error("Trailing characters in RHS");
		} catch (...) {
			delete left;
			delete right;
			throw;
		}
		
		return {left, right, is_iff};
	}
};

class ExpertSystem {
private:
	vector<Rule> ast_rules;
	vector<Clause> clauses;
	uint32_t initial_facts = 0;
	uint32_t rhs_vars = 0;
	vector<char> queries;
	int next_var = 26;

	int to_cnf(Node* n) {
		if (n->op == Op::VAR) return n->var - 'A';
		if (n->op == Op::NOT) {
			int c = to_cnf(n->left);
			int v = next_var++;
			Clause c1, c2;
			c1.add_neg(v); c1.add_neg(c);
			c2.add_pos(v); c2.add_pos(c);
			clauses.push_back(c1);
			clauses.push_back(c2);
			return v;
		}
		if (n->op == Op::AND) {
			int l = to_cnf(n->left);
			int r = to_cnf(n->right);
			int v = next_var++;
			Clause c1, c2, c3;
			c1.add_neg(v); c1.add_pos(l);
			c2.add_neg(v); c2.add_pos(r);
			c3.add_pos(v); c3.add_neg(l); c3.add_neg(r);
			clauses.push_back(c1); clauses.push_back(c2); clauses.push_back(c3);
			return v;
		}
		if (n->op == Op::OR) {
			int l = to_cnf(n->left);
			int r = to_cnf(n->right);
			int v = next_var++;
			Clause c1, c2, c3;
			c1.add_neg(v); c1.add_pos(l); c1.add_pos(r);
			c2.add_pos(v); c2.add_neg(l);
			c3.add_pos(v); c3.add_neg(r);
			clauses.push_back(c1); clauses.push_back(c2); clauses.push_back(c3);
			return v;
		}
		if (n->op == Op::XOR) {
			int l = to_cnf(n->left);
			int r = to_cnf(n->right);
			int v = next_var++;
			Clause c1, c2, c3, c4;
			c1.add_neg(v); c1.add_pos(l); c1.add_pos(r);
			c2.add_neg(v); c2.add_neg(l); c2.add_neg(r);
			c3.add_pos(v); c3.add_neg(l); c3.add_pos(r);
			c4.add_pos(v); c4.add_pos(l); c4.add_neg(r);
			clauses.push_back(c1); clauses.push_back(c2); clauses.push_back(c3); clauses.push_back(c4);
			return v;
		}
		return 0;
	}

	void extract_rhs(Node* n) {
		if (!n) return;
		if (n->op == Op::VAR) rhs_vars |= (1u << (n->var - 'A'));
		extract_rhs(n->left);
		extract_rhs(n->right);
	}

	bool dpll(State state) {
		bool changed = true;
		while (changed) {
			changed = false;
			for (const auto& c : clauses) {
				bool is_sat = false;
				int unassigned_count = 0;
				int last_var = -1;
				bool last_val = false;

				for (int i = 0; i < 4; ++i) {
					if ((state.val[i] & state.mask[i] & c.pos[i]) || (~state.val[i] & state.mask[i] & c.neg[i])) {
						is_sat = true;
						break;
					}
				}
				if (is_sat) continue;

				for (int i = 0; i < 4; ++i) {
					uint64_t upos = c.pos[i] & ~state.mask[i];
					uint64_t uneg = c.neg[i] & ~state.mask[i];
					if (upos) {
						unassigned_count += __builtin_popcountll(upos);
						last_var = i * 64 + __builtin_ctzll(upos);
						last_val = true;
					}
					if (uneg) {
						unassigned_count += __builtin_popcountll(uneg);
						last_var = i * 64 + __builtin_ctzll(uneg);
						last_val = false;
					}
				}

				if (unassigned_count == 0) return false;
				if (unassigned_count == 1) {
					state.assign(last_var, last_val);
					changed = true;
				}
			}
		}

		int branch_var = -1;
		for (int i = 0; i < next_var; ++i) {
			if (!state.is_assigned(i)) {
				branch_var = i;
				break;
			}
		}

		if (branch_var == -1) return true;

		State state_true = state;
		state_true.assign(branch_var, true);
		if (dpll(state_true)) return true;

		State state_false = state;
		state_false.assign(branch_var, false);
		return dpll(state_false);
	}

public:
	~ExpertSystem() {
		for (auto& r : ast_rules) {
			delete r.left;
			delete r.right;
		}
	}

	bool parse_line(const string& raw_line, int line_num) {
		Parser p;
		string line = p.clean_string(raw_line);
		if (line.empty()) return true;

		try {
			if (line[0] == '=') {
				for (size_t i = 1; i < line.size(); ++i) {
					if (line[i] >= 'A' && line[i] <= 'Z') initial_facts |= (1u << (line[i] - 'A'));
					else throw runtime_error("Invalid fact character");
				}
			} else if (line[0] == '?') {
				for (size_t i = 1; i < line.size(); ++i) {
					if (line[i] >= 'A' && line[i] <= 'Z') queries.push_back(line[i]);
					else throw runtime_error("Invalid query character");
				}
			} else {
				Rule r = p.parse_rule(line);
				ast_rules.push_back(r);
				extract_rhs(r.right);
				if (r.is_iff) extract_rhs(r.left);
			}
		} catch (const exception& e) {
			cout << "Syntax error on line " << line_num << ": " << e.what() << endl;
			return false;
		}
		return true;
	}

	void compile() {
		for (const auto& r : ast_rules) {
			int l = to_cnf(r.left);
			int r_var = to_cnf(r.right);
			Clause c1;
			c1.add_neg(l); c1.add_pos(r_var);
			clauses.push_back(c1);
			if (r.is_iff) {
				Clause c2;
				c2.add_neg(r_var); c2.add_pos(l);
				clauses.push_back(c2);
			}
		}
		for (int i = 0; i < 26; ++i) {
			if ((initial_facts >> i) & 1) {
				Clause c;
				c.add_pos(i);
				clauses.push_back(c);
			} else if (!((rhs_vars >> i) & 1)) {
				Clause c;
				c.add_neg(i);
				clauses.push_back(c);
			}
		}
	}

	void solve() {
		compile();
		State empty_state;
		
		if (!dpll(empty_state)) {
			cout << "Error: Contradiction in facts or rules." << endl;
			return;
		}

		for (char q : queries) {
			int var_idx = q - 'A';
			State st_true;
			st_true.assign(var_idx, true);
			State st_false;
			st_false.assign(var_idx, false);

			bool can_be_true = dpll(st_true);
			bool can_be_false = dpll(st_false);

			if (!can_be_true && !can_be_false) cout << q << " is Contradiction" << endl;
			else if (can_be_true && !can_be_false) cout << q << " is True" << endl;
			else if (!can_be_true && can_be_false) cout << q << " is False" << endl;
			else cout << q << " is Undetermined" << endl;
		}
	}
};

int main(int argc, char** argv) {
	Timer timer;

	if (argc != 2) return 1;
	ifstream file(argv[1]);
	if (!file.is_open()) return 1;

	ExpertSystem es;
	string line;
	int line_num = 1;
	while (getline(file, line)) {
		if (!es.parse_line(line, line_num++)) return 1;
	}

	es.solve();
	cout << timer.elapsed() << " ms" << endl;
	return 0;
}
