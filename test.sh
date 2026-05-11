#!/bin/sh

SCHEME="${SCHEME:-./scheme}"
FAILED=0

result_of() {
    printf '%s' "$1" | "$SCHEME" 2>/dev/null | \
        sed -n '/^embscheme/d; /^Type/d; /^> /d; /^\. /d; /^$/d; p'
}

test_expr() {
    local desc="$1" input="$2" expected="$3"
    local result
    result=$(result_of "$input")
    local r_trim; r_trim=$(echo "$result" | tr -d '[:space:]')
    local e_trim; e_trim=$(echo "$expected" | tr -d '[:space:]')
    if [ "$r_trim" = "$e_trim" ]; then
        printf "  PASS  %s\n" "$desc"
    else
        printf "  FAIL  %s\n" "$desc"
        printf "        input:    %s\n" "$input"
        printf "        expected: %s\n" "$expected"
        printf "        got:      %s\n" "$result"
        FAILED=1
    fi
}

echo "scheme test suite"
echo ""

echo "--- arithmetic ---"
test_expr "addition"       '(+ 1 2 3)' '6'
test_expr "subtraction"    '(- 10 3 2)' '5'
test_expr "negation"       '(- 5)' '-5'
test_expr "multiplication" '(* 2 3 4)' '24'
test_expr "division"       '(/ 10 2)' '5'
test_expr "reciprocal"     '(/ 10)' '0.1'

echo ""
echo "--- comparison ---"
test_expr "less"           '(< 1 2 3)' '#t'
test_expr "less false"     '(< 3 2 1)' '#f'
test_expr "greater"        '(> 3 2 1)' '#t'
test_expr "less-equal"     '(<= 1 2 2 3)' '#t'
test_expr "greater-equal"  '(>= 3 3 2)' '#t'
test_expr "equal numbers"  '(= 42 42)' '#t'

echo ""
echo "--- booleans ---"
test_expr "not"            '(not #f)' '#t'
test_expr "boolean?"       '(boolean? #f)' '#t'
test_expr "and"            '(and #t 42)' '42'
test_expr "or"             '(or #f 99)' '99'

echo ""
echo "--- pairs and lists ---"
test_expr "cons"           '(cons 1 2)' '(1 . 2)'
test_expr "car"            "(car '(1 2 3))" '1'
test_expr "cdr"            "(cdr '(1 2 3))" '(2 3)'
test_expr "list"           '(list 1 2 3)' '(1 2 3)'
test_expr "length"         "(length '(1 2 3 4))" '4'
test_expr "append"         "(append '(1 2) '(3 4))" '(1 2 3 4)'
test_expr "reverse"        "(reverse '(1 2 3))" '(3 2 1)'
test_expr "null?"          "(null? '())" '#t'
test_expr "pair?"          "(pair? '(1 . 2))" '#t'
test_expr "set-car!"       "(define x '(1 2)) (set-car! x 99) x" '(99 2)'
test_expr "set-cdr!"       "(define x '(1 2)) (set-cdr! x '(3)) x" '(1 3)'

echo ""
echo "--- conditionals ---"
test_expr "if true"        '(if #t 1 2)' '1'
test_expr "if false"       '(if #f 1 2)' '2'
test_expr "cond"           "(cond ((> 3 2) 'bigger) (else 'smaller))" 'bigger'
test_expr "cond else"      "(cond ((> 2 3) 'bigger) (else 'smaller))" 'smaller'

echo ""
echo "--- factorial ---"
F='(lambda (n) (if (<= n 1) 1 (* n (f (- n 1)))))'
test_expr "fact 0"  "(define f $F) (f 0)" '1'
test_expr "fact 5"  "(define f $F) (f 5)" '120'
test_expr "fact 10" "(define f $F) (f 10)" '3628800'

echo ""
echo "--- fibonacci ---"
FB='(lambda (n) (if (<= n 1) n (+ (fb (- n 1)) (fb (- n 2)))))'
test_expr "fib 0"  "(define fb $FB) (fb 0)" '0'
test_expr "fib 1"  "(define fb $FB) (fb 1)" '1'
test_expr "fib 10" "(define fb $FB) (fb 10)" '55'
test_expr "fib 20" "(define fb $FB) (fb 20)" '6765'

echo ""
echo "--- lambda and closures ---"
test_expr "lambda"           '((lambda (x) (* x x)) 7)' '49'
test_expr "closure"          "(define (mk) (let ((c 0)) (lambda () (set! c (+ c 1)) c))) (define c (mk)) (c) (c) (c)" '3'

echo ""
echo "--- let / let* / letrec ---"
test_expr "let"              '(let ((x 5) (y 3)) (+ x y))' '8'
test_expr "let*"             "(let* ((x 5) (y (+ x 2))) y)" '7'
test_expr "letrec"           "(letrec ((ev (lambda (n) (if (= n 0) #t (od (- n 1))))) (od (lambda (n) (if (= n 0) #f (ev (- n 1)))))) (ev 6))" '#t'

echo ""
echo "--- quasiquote ---"
test_expr "qq list"          '`(a b c)' '(a b c)'
test_expr "qq unquote"       '`(a ,(+ 1 2) c)' '(a 3 c)'
test_expr "qq splicing"      "(define lst '(1 2 3)) \`(a ,@lst b)" '(a 1 2 3 b)'

echo ""
echo "--- higher-order ---"
test_expr "map"              "(map (lambda (x) (* x 2)) '(1 2 3))" '(2 4 6)'
test_expr "filter"           "(filter (lambda (x) (> x 2)) '(1 2 3 4))" '(3 4)'
test_expr "member"           "(member 3 '(1 2 3 4 5))" '(3 4 5)'
test_expr "assoc"            "(assoc 'b '((a . 1) (b . 2) (c . 3)))" '(b . 2)'
test_expr "for-each"         "(for-each display '(a b c))" 'abc()'

echo ""
echo "--- type predicates ---"
test_expr "number?"          '(number? 42)' '#t'
test_expr "string?"          '(string? "hi")' '#t'
test_expr "symbol?"          "(symbol? 'x)" '#t'
test_expr "procedure? prim"  '(procedure? +)' '#t'
test_expr "procedure? lambda" '(procedure? (lambda (x) x))' '#t'

echo ""
echo "--- type conversion ---"
test_expr "number->string"   '(number->string 42)' '"42"'
test_expr "string->number"   '(string->number "3.14")' '3.14'
test_expr "symbol->string"   "(symbol->string 'hello)" '"hello"'
test_expr "string->symbol"   '(string->symbol "world")' 'world'

echo ""
echo "--- eval / apply ---"
test_expr "eval"             "(eval '(+ 1 2))" '3'
test_expr "apply"            "(apply + '(1 2 3))" '6'

echo ""
echo "--- equality ---"
test_expr "eq? numbers"      '(eq? 1 1)' '#t'
test_expr "eq? symbols"      "(eq? 'a 'a)" '#t'
test_expr "eqv? numbers"     '(eqv? 42 42)' '#t'
test_expr "equal? lists"     "(equal? '(1 2 3) '(1 2 3))" '#t'

echo ""
echo "--- error handling ---"
result=$(result_of '(+ "a" 1)')
if echo "$result" | grep -qi "error"; then
    printf "  PASS  type error\n"
else
    printf "  FAIL  type error not detected (got: %s)\n" "$result"
    FAILED=1
fi

echo ""
if [ "$FAILED" = "0" ]; then
    echo "All tests passed."
else
    echo "Some tests FAILED."
fi
exit $FAILED
