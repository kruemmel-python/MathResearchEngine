#include "numeric_evaluator.hpp"
#include <cmath>
#include <random>

namespace mre {

struct EvalValue {
    double val = 0.0;
    bool valid = true;
    std::string err;
};

class ExprParser {
    std::string src_;
    size_t pos_ = 0;
    double iterator_ = std::numeric_limits<double>::quiet_NaN();

    void skipSpace() {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) {
            pos_++;
        }
    }

    char peek() {
        skipSpace();
        return pos_ < src_.size() ? src_[pos_] : '\0';
    }

    char get() {
        skipSpace();
        return pos_ < src_.size() ? src_[pos_++] : '\0';
    }

public:
    explicit ExprParser(const std::string& s, double iterator = std::numeric_limits<double>::quiet_NaN())
        : src_(s), iterator_(iterator) {}

    EvalValue parse(double x, double y) {
        auto result = parseExpr(x, y);
        if (result.valid && peek() != '\0') {
            return {0.0, false, "Unexpected trailing character: " + std::string(1, peek())};
        }
        return result;
    }

    EvalValue parseExpr(double x, double y) {
        auto left = parseTerm(x, y);
        if (!left.valid) return left;

        while (true) {
            char op = peek();
            if (op == '+' || op == '-') {
                get();
                auto right = parseTerm(x, y);
                if (!right.valid) return right;
                if (op == '+') left.val += right.val;
                else left.val -= right.val;
            } else {
                break;
            }
        }
        return left;
    }

    EvalValue parseTerm(double x, double y) {
        auto left = parseFactor(x, y);
        if (!left.valid) return left;

        while (true) {
            char op = peek();
            if (op == '*' || op == '/') {
                get();
                auto right = parseFactor(x, y);
                if (!right.valid) return right;
                if (op == '*') {
                    left.val *= right.val;
                } else {
                    if (std::abs(right.val) < 1e-12) {
                        return {0.0, false, "Division by zero"};
                    }
                    left.val /= right.val;
                }
            } else if (op == '(' || op == 'x' || op == 'X' || op == 'y' || op == 'Y' ||
                       op == 'n' || op == 'N' || op == 'i' || op == 'I') {
                // Standard compact mathematical notation: 2x, 2i, x(y+1).
                auto right = parseFactor(x, y);
                if (!right.valid) return right;
                left.val *= right.val;
            } else {
                break;
            }
        }
        return left;
    }

    EvalValue parseFactor(double x, double y) {
        auto base = parsePrimary(x, y);
        if (!base.valid) return base;

        if (peek() == '^') {
            get();
            auto exp = parsePrimary(x, y);
            if (!exp.valid) return exp;
            if (base.val < 0.0 && std::floor(exp.val) != exp.val) {
                return {0.0, false, "Negative base with non-integer exponent"};
            }
            base.val = std::pow(base.val, exp.val);
            if (std::isnan(base.val) || std::isinf(base.val)) {
                return {0.0, false, "Numeric overflow or NaN in pow"};
            }
        }
        return base;
    }

    EvalValue parsePrimary(double x, double y) {
        skipSpace();
        char c = peek();
        // Keep the expression language deliberately small, but support the
        // elementary square root needed for dimensionless proper-time factors
        // such as sqrt(1-(v/c)^2).
        if (src_.compare(pos_, 4, "sqrt") == 0) {
            pos_ += 4;
            if (get() != '(') return {0.0, false, "sqrt requires parentheses"};
            auto res = parseExpr(x, y);
            if (!res.valid) return res;
            if (get() != ')') return {0.0, false, "Mismatched parentheses in sqrt"};
            if (res.val < 0.0) return {0.0, false, "sqrt of a negative value"};
            res.val = std::sqrt(res.val);
            return res;
        }
        if (c == '-') {
            get();
            auto res = parsePrimary(x, y);
            if (res.valid) res.val = -res.val;
            return res;
        }
        if (c == '(') {
            get();
            auto res = parseExpr(x, y);
            if (peek() == ')') get();
            else return {0.0, false, "Mismatched parentheses"};
            return res;
        }
        if (c == 'x' || c == 'X') {
            get();
            return {x, true, ""};
        }
        // Research prompts commonly use n for a one-dimensional natural-number
        // parameter. The evaluator still samples its single numeric axis x;
        // accepting n as an alias lets the verification bridge reject or
        // survive the actual expression rather than failing only on notation.
        if (c == 'n' || c == 'N') {
            get();
            return {x, true, ""};
        }
        if (c == 'y' || c == 'Y') {
            get();
            return {y, true, ""};
        }
        if (c == 'i' || c == 'I') {
            get();
            if (std::isnan(iterator_)) return {0.0, false, "Summation iterator used outside sum"};
            return {iterator_, true, ""};
        }
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') {
            size_t start = pos_;
            while (pos_ < src_.size() && (std::isdigit(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '.')) {
                pos_++;
            }
            try {
                double v = std::stod(src_.substr(start, pos_ - start));
                return {v, true, ""};
            } catch (...) {
                return {0.0, false, "Invalid number format"};
            }
        }
        return {0.0, false, "Unexpected character: " + std::string(1, c)};
    }
};

std::string trimSpaces(std::string value) {
    value.erase(std::remove_if(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c) != 0; }), value.end());
    for (size_t pos = 0; (pos = value.find("\xC2\xB7", pos)) != std::string::npos; ++pos) value.replace(pos, 2, "*");
    for (size_t pos = 0; (pos = value.find("\xC3\x97", pos)) != std::string::npos; ++pos) value.replace(pos, 2, "*");
    return value;
}

EvalValue evaluateExpression(const std::string& expression, double x, double y) {
    const std::string compact = trimSpaces(expression);
    // Supported finite-sum notation: sum_{i=1}^n(<expression in i,n,x,y>).
    // It intentionally accepts only a bounded, explicit natural upper limit.
    if (compact.rfind("sum_{", 0) == 0 && compact.size() > 12) {
        const size_t equals = compact.find("=1}^");
        if (equals == std::string::npos || equals != 6 || compact[5] != 'i') {
            return {0.0, false, "Unsupported summation header; expected sum_{i=1}^n"};
        }
        const size_t upperBound = equals + 4;
        if (upperBound >= compact.size() || compact[upperBound] != 'n') {
            return {0.0, false, "Summation upper bound must be n"};
        }
        std::string body = compact.substr(upperBound + 1);
        if (body.size() >= 2 && body.front() == '(' && body.back() == ')') body = body.substr(1, body.size() - 2);
        if (body.empty()) return {0.0, false, "Summation body is empty"};
        if (x < 0.0 || std::floor(x) != x) return {0.0, false, "Summation requires a non-negative integer n"};
        if (x > 10000.0) return {0.0, false, "Summation bound exceeds safety limit"};
        double total = 0.0;
        for (int index = 1; index <= static_cast<int>(x); ++index) {
            const EvalValue term = ExprParser(body, static_cast<double>(index)).parse(x, y);
            if (!term.valid) return term;
            total += term.val;
            if (!std::isfinite(total)) return {0.0, false, "Summation overflow or NaN"};
        }
        return {total, true, ""};
    }
    return ExprParser(expression).parse(x, y);
}

NumericResult NumericEvaluator::testHypothesis(
    const std::string& lhs_expr,
    const std::string& rhs_expr,
    uint64_t seed
) {
    return testHypothesis(lhs_expr, rhs_expr, seed, false);
}

NumericResult NumericEvaluator::testHypothesis(
    const std::string& lhs_expr,
    const std::string& rhs_expr,
    uint64_t seed,
    bool natural_domain
) {
    NumericResult result;

    // Probe points
    const std::vector<double> probes = natural_domain
        // AXIOMA's finite-sum candidates state n >= 1 unless they explicitly
        // declare a zero case.  Do not manufacture a counterexample outside
        // that declared research domain.
        ? std::vector<double>{1.0, 2.0, 3.0, 5.0, 10.0, 25.0}
        : std::vector<double>{-10.0, -5.0, -2.0, -1.0, -0.5, 0.0, 0.5, 1.0, 2.0, 5.0, 10.0};
    int tested = 0;

    // 1. Grid testing on probes
    for (double x : probes) {
        for (double y : probes) {
            auto v1 = evaluateExpression(lhs_expr, x, y);
            auto v2 = evaluateExpression(rhs_expr, x, y);

            if (!v1.valid || !v2.valid) {
                // If parsing fundamentally fails on simple valid input, it's not a numeric expression
                if (tested == 0 && (v1.err.find("Unexpected character") != std::string::npos ||
                                   v2.err.find("Unexpected character") != std::string::npos)) {
                    result.verdict = NumericVerdict::NotApplicable;
                    result.details = "Expression not supported by numeric evaluator: " + v1.err + " / " + v2.err;
                    return result;
                }
                // Otherwise it's a domain boundary / singularity (e.g. division by zero at x=0)
                continue;
            }

            tested++;
            if (result.first_observation.empty()) {
                std::ostringstream observation;
                observation << "x=" << x << ", y=" << y << " (LHS=" << v1.val << ", RHS=" << v2.val << ")";
                result.first_observation = observation.str();
            }
            if (std::abs(v1.val - v2.val) > 1e-9) {
                result.verdict = NumericVerdict::Counterexample;
                std::ostringstream ss;
                ss << "x=" << x << ", y=" << y << " (LHS=" << v1.val << " != RHS=" << v2.val << ")";
                result.counterexample_point = ss.str();
                result.points_tested = tested;
                result.details = "Counterexample found at probe grid point";
                return result;
            }
        }
    }

    // 2. Randomized testing from seed
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> dist(-50.0, 50.0);
    std::uniform_int_distribution<int> natural_dist(0, 50);

    for (int i = 0; i < 40; ++i) {
        double x = natural_domain ? static_cast<double>(natural_dist(rng)) : dist(rng);
        double y = natural_domain ? static_cast<double>(natural_dist(rng)) : dist(rng);

        auto v1 = evaluateExpression(lhs_expr, x, y);
        auto v2 = evaluateExpression(rhs_expr, x, y);

        if (!v1.valid || !v2.valid) continue;

        tested++;
        if (result.first_observation.empty()) {
            std::ostringstream observation;
            observation << "x=" << x << ", y=" << y << " (LHS=" << v1.val << ", RHS=" << v2.val << ")";
            result.first_observation = observation.str();
        }
        if (std::abs(v1.val - v2.val) > 1e-9) {
            result.verdict = NumericVerdict::Counterexample;
            std::ostringstream ss;
            ss << "x=" << x << ", y=" << y << " (LHS=" << v1.val << " != RHS=" << v2.val << ")";
            result.counterexample_point = ss.str();
            result.points_tested = tested;
            result.details = "Counterexample found during randomized testing";
            return result;
        }
    }

    if (tested > 0) {
        result.verdict = NumericVerdict::Survived;
        result.points_tested = tested;
        result.details = "Survived " + std::to_string(tested) + " numerical probe points (NOT a formal proof)";
    } else {
        result.verdict = NumericVerdict::NotApplicable;
        result.details = "Could not evaluate numeric probes";
    }

    return result;
}

NumericResult NumericEvaluator::testStatement(const std::string& statement, uint64_t seed) {
    // Look for equality sign '='
    size_t eqPos = statement.find('=');
    if (eqPos == std::string::npos) {
        NumericResult res;
        res.verdict = NumericVerdict::NotApplicable;
        res.details = "No equality relation found in statement";
        return res;
    }

    // Find colon if quantified: ∀ (x y : Nat), lhs = rhs
    size_t startLhs = 0;
    size_t colonPos = statement.find(':');
    if (colonPos != std::string::npos && colonPos < eqPos) {
        startLhs = colonPos + 1;
    }

    std::string lhs = trim(statement.substr(startLhs, eqPos - startLhs));
    std::string rhs = trim(statement.substr(eqPos + 1));

    // Remove any trailing ":= by ..." or ":="
    size_t byPos = rhs.find(":=");
    if (byPos != std::string::npos) {
        rhs = trim(rhs.substr(0, byPos));
    }

    return testHypothesis(lhs, rhs, seed);
}

} // namespace mre
