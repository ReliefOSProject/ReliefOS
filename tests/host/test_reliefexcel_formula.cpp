#include "formula.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

using namespace rx;

static void expect_number(const Value &value, double expected)
{
    assert(value.kind == ValueKind::Number);
    assert(value.number == expected);
}

static void expect_boolean(const Value &value, bool expected)
{
    assert(value.kind == ValueKind::Boolean);
    assert(value.text == (expected ? "TRUE" : "FALSE"));
}

static void expect_text(const Value &value, const char *expected)
{
    assert(value.kind == ValueKind::Text);
    assert(value.text == expected);
}

static void expect_error(const Value &value, const char *expected)
{
    assert(value.kind == ValueKind::Error);
    assert(value.text == expected);
}

static void set(Workbook &book, uint32_t sheet, int row, int col,
                const char *input, bool literal = false)
{
    assert(book.set_input(sheet, row, col, input, literal));
}

static uint32_t add_sheet(Workbook &book, const char *name)
{
    Sheet sheet;
    sheet.id = book.next_id++;
    assert(sheet.name.set(name));
    uint32_t id = sheet.id;
    assert(book.sheets.push(static_cast<Sheet &&>(sheet)));
    return id;
}

static void test_operators_literals_and_errors(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    set(book, id, 0, 0, "=1+2*3");
    expect_number(evaluate(book, id, 0, 0), 7);
    set(book, id, 0, 1, "=(1+2)*3");
    expect_number(evaluate(book, id, 0, 1), 9);
    set(book, id, 0, 2, "=10/2-3");
    expect_number(evaluate(book, id, 0, 2), 2);
    set(book, id, 0, 3, "=\"你好\"&\"，世界\"");
    expect_text(evaluate(book, id, 0, 3), "你好，世界");
    set(book, id, 0, 4, "=TRUE");
    expect_boolean(evaluate(book, id, 0, 4), true);
    set(book, id, 0, 5, "=2<=2");
    expect_boolean(evaluate(book, id, 0, 5), true);
    set(book, id, 0, 6, "=\"a\"<>\"b\"");
    expect_boolean(evaluate(book, id, 0, 6), true);
    set(book, id, 0, 7, "=1/0");
    expect_error(evaluate(book, id, 0, 7), "#DIV/0!");
    set(book, id, 0, 8, "=UNKNOWNFUNC(1)");
    expect_error(evaluate(book, id, 0, 8), "#NAME?");
    set(book, id, 0, 13, "=_xlfn.SUM(1,2)");
    expect_number(evaluate(book, id, 0, 13), 3);
    assert(book.get(id, 0, 13)->input == "=_xlfn.SUM(1,2)");
    set(book, id, 0, 14, "=_XLWS.SUM(3,4)");
    expect_number(evaluate(book, id, 0, 14), 7);
    set(book, id, 0, 15, "=_xlfn._xlws.SUM(5,6)");
    expect_number(evaluate(book, id, 0, 15), 11);
    set(book, id, 0, 16, "=_xlfn.UNKNOWNFUNC(1)");
    expect_error(evaluate(book, id, 0, 16), "#NAME?");
    set(book, id, 0, 11, "=LOG11(100)");
    expect_error(evaluate(book, id, 0, 11), "#NAME?");
    set(book, id, 0, 12, "=[External]Sheet1!A1");
    expect_error(evaluate(book, id, 0, 12), "#REF!");
    set(book, id, 1, 12, "=A1:A2");
    expect_error(evaluate(book, id, 1, 12), "#VALUE!");
    expect_error(evaluate(book, id, 1, 12), "#VALUE!");
    set(book, id, 1, 13, "=M2+1");
    expect_error(evaluate(book, id, 1, 13), "#VALUE!");
    set(book, id, 0, 9, "=1+");
    expect_error(evaluate(book, id, 0, 9), "#VALUE!");
    set(book, id, 0, 10, "=MissingSheet!A1");
    expect_error(evaluate(book, id, 0, 10), "#REF!");
}

static void test_references_functions_and_lazy_if(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    uint32_t sales = add_sheet(book, "销售 数据");
    set(book, sales, 0, 0, "1");
    set(book, sales, 1, 0, "2");
    set(book, sales, 2, 0, "apple");
    set(book, sales, 0, 1, "=SUM(A1:A3)");
    expect_number(evaluate(book, sales, 0, 1), 3);
    set(book, sales, 1, 1, "=AVERAGE(A1:A3)");
    expect_number(evaluate(book, sales, 1, 1), 1.5);
    set(book, sales, 2, 1, "=MIN(A1:A3)");
    expect_number(evaluate(book, sales, 2, 1), 1);
    set(book, sales, 3, 1, "=MAX(A1:A3)");
    expect_number(evaluate(book, sales, 3, 1), 2);
    set(book, sales, 4, 1, "=COUNT(A1:A4)");
    expect_number(evaluate(book, sales, 4, 1), 2);
    set(book, sales, 5, 1, "=COUNTA(A1:A4)");
    expect_number(evaluate(book, sales, 5, 1), 3);
    set(book, sales, 6, 1, "=COUNTIF(A1:A3,\">=2\")");
    expect_number(evaluate(book, sales, 6, 1), 1);
    set(book, sales, 7, 1, "=COUNTIF(A1:A3,\"a*\")");
    expect_number(evaluate(book, sales, 7, 1), 1);
    set(book, sales, 8, 1, "=SUMIF(A1:A3,\">1\",A1:A3)");
    expect_number(evaluate(book, sales, 8, 1), 2);
    set(book, sales, 9, 1, "=SUMIF(A1:B2,\">0\",A1:D1)");
    expect_error(evaluate(book, sales, 9, 1), "#VALUE!");
    set(book, sales, 4, 0, "=\"\"");
    set(book, sales, 5, 0, "*", true);
    set(book, sales, 10, 1, "=COUNTIF(A1:A6,\"~*\")");
    expect_number(evaluate(book, sales, 10, 1), 1);
    set(book, id, 0, 0, "='销售 数据'!$A$1+'销售 数据'!A2");
    expect_number(evaluate(book, id, 0, 0), 3);
    set(book, id, 0, 1, "=IF(FALSE,A2,42)");
    expect_number(evaluate(book, id, 0, 1), 42);
    set(book, id, 0, 2, "=IF(FALSE,A3,7)");
    expect_number(evaluate(book, id, 0, 2), 7);
    set(book, id, 0, 3, "=ROUND(1.234,2)+ABS(-3)");
    expect_number(evaluate(book, id, 0, 3), 4.23);
}

static void test_sumif_uses_evaluated_sum_range_values(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    set(book, id, 0, 0, "=1");
    set(book, id, 1, 0, "=2");
    set(book, id, 0, 1, "=A1*10");
    set(book, id, 1, 1, "=A2*10");
    set(book, id, 0, 2, "=SUMIF(A1:A2,\">1\",B1:B2)");

    expect_number(evaluate(book, id, 0, 2), 20);
}

static void test_sumif_propagates_errors_from_sum_range(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    set(book, id, 0, 0, "=1");
    set(book, id, 1, 0, "=2");
    set(book, id, 0, 1, "=A1*10");
    set(book, id, 1, 1, "=1/0");
    set(book, id, 0, 2, "=SUMIF(A1:A2,\">1\",B1:B2)");

    expect_error(evaluate(book, id, 0, 2), "#DIV/0!");
}

static void test_countif_escaped_wildcard_does_not_match_empty_text(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    set(book, id, 0, 0, "=\"\"");
    set(book, id, 1, 0, "*", true);
    set(book, id, 0, 1, "=COUNTIF(A1:A2,\"~*\")");

    expect_number(evaluate(book, id, 0, 1), 1);
}

static void test_cache_invalidation_and_cycles(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    set(book, id, 0, 0, "3");
    set(book, id, 0, 1, "=A1*2");
    expect_number(evaluate(book, id, 0, 1), 6);
    set(book, id, 0, 0, "4");
    expect_number(evaluate(book, id, 0, 1), 8);
    set(book, id, 1, 0, "=B2+1");
    set(book, id, 1, 1, "=A2+1");
    expect_error(evaluate(book, id, 1, 0), "#CYCLE!");
}

static void test_translation_and_structural_reference_rewrites(void)
{
    Text output;
    assert(translate_formula(output,
        "=A1+$B2+C$3+$D$4&\" A1 and $B2 \"\"text\"\"\"", 2, 3));
    assert(output == "=D3+$B4+F$3+$D$4&\" A1 and $B2 \"\"text\"\"\"");
    assert(translate_formula(output, "=A1", -1, 0));
    assert(output == "=#REF!");
    assert(translate_formula(output, "='任意 页'!$A1+Sheet!B$2+LOG10(100)", 1, 1));
    assert(output == "='任意 页'!$A2+Sheet!C$2+LOG10(100)");

    Workbook book;
    assert(book.init());
    uint32_t data = book.active_id;
    uint32_t formulas = add_sheet(book, "结果");
    set(book, formulas, 0, 0,
        "=Data!$A$3+Data!B$3+SUM(Data!A1:A4)&\"Data!A3\"");
    Sheet *data_sheet = book.sheet(data);
    assert(data_sheet);
    assert(data_sheet->name.set("Data"));
    assert(rewrite_axis(book, data, true, 2, 1, false));
    const Cell *changed = book.get(formulas, 0, 0);
    assert(changed);
    assert(changed->input == "=Data!$A$4+Data!B$4+SUM(Data!A1:A5)&\"Data!A3\"");

    set(book, formulas, 0, 1, "=LOG10(A1)+Data!A1");
    assert(rewrite_axis(book, data, true, 0, 1, false));
    changed = book.get(formulas, 0, 1);
    assert(changed);
    assert(changed->input == "=LOG10(A1)+Data!A2");

    set(book, formulas, 1, 0, "=SUM(Data!A1:A5)+Data!$B$4");
    assert(rewrite_axis(book, data, true, 1, 2, true));
    changed = book.get(formulas, 1, 0);
    assert(changed);
    assert(changed->input == "=SUM(Data!A1:A3)+Data!$B$2");

    set(book, formulas, 2, 0, "=SUM(Data!A3:A4)");
    assert(rewrite_axis(book, data, true, 2, 2, true));
    changed = book.get(formulas, 2, 0);
    assert(changed);
    assert(changed->input == "=SUM(#REF!)");
    expect_error(evaluate(book, formulas, 2, 0), "#REF!");
}

static void test_quote_safe_sheet_rename_and_delete(void)
{
    Workbook book;
    assert(book.init());
    uint32_t source = add_sheet(book, "旧 名称");
    uint32_t formulas = book.active_id;
    set(book, source, 0, 0, "9");
    set(book, formulas, 0, 0,
        "='旧 名称'!A1&\"旧 名称!A1\"&SUM('旧 名称'!A1:A1)");
    assert(rewrite_sheet_name(book, "旧 名称", "新 名称"));
    const Cell *changed = book.get(formulas, 0, 0);
    assert(changed);
    assert(changed->input ==
        "='新 名称'!A1&\"旧 名称!A1\"&SUM('新 名称'!A1:A1)");
    set(book, formulas, 1, 0, "=SUM('新 名称'!A1:A1)");
    assert(rewrite_sheet_name(book, "新 名称", nullptr));
    changed = book.get(formulas, 1, 0);
    assert(changed);
    assert(changed->input == "=SUM(#REF!)");
    expect_error(evaluate(book, formulas, 1, 0), "#REF!");
}

struct ProgressState { unsigned calls; bool cancel; };

static bool progress(void *context, unsigned completed, unsigned total)
{
    ProgressState *state = static_cast<ProgressState *>(context);
    assert(completed <= total);
    ++state->calls;
    return !state->cancel;
}

static void test_recalculate_progress_and_long_dependency_chain(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    char formula[40];
    for (int row = 0; row < LegacyMaxRows; ++row) {
        if (row == 0) set(book, id, row, 0, "1");
        else {
            snprintf(formula, sizeof(formula), "=A%d+1", row);
            set(book, id, row, 0, formula);
        }
    }
    expect_number(evaluate(book, id, LegacyMaxRows - 1, 0), LegacyMaxRows);
    book.invalidate();
    ProgressState state = { 0, true };
    assert(!recalculate(book, progress, &state));
    assert(state.calls > 0);
    state.calls = 0;
    state.cancel = false;
    assert(recalculate(book, progress, &state));
    assert(state.calls > 0);
    expect_number(evaluate(book, id, LegacyMaxRows - 1, 0), LegacyMaxRows);
}

static void test_office_functions(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    set(book, id, 0, 0, "2");
    set(book, id, 1, 0, "4");
    set(book, id, 2, 0, "=A2+1");
    set(book, id, 0, 1, "First");
    set(book, id, 1, 1, "中");
    set(book, id, 2, 1, "末");
    set(book, id, 3, 1, R"(="")");
    set(book, id, 0, 2, "Apple");
    set(book, id, 1, 2, "apple");
    set(book, id, 2, 2, "pear");
    set(book, id, 0, 3, "FALSE");
    set(book, id, 1, 3, "TRUE");
    set(book, id, 2, 3, "text");
    set(book, id, 0, 4, "9");
    set(book, id, 1, 4, "4");
    set(book, id, 2, 4, "1");
    set(book, id, 0, 5, "001", true);
    set(book, id, 1, 5, "1");
    uint32_t other = add_sheet(book, "其他 表");
    set(book, other, 0, 0, "跨表");
    set(book, other, 1, 0, "=1+2");
    set(book, other, 2, 0, "=1/0");
    auto result = [&](const char *formula) {
        set(book, id, 50, 0, formula);
        return evaluate(book, id, 50, 0);
    };
    expect_number(result("=2^3^2"), 64);
    expect_number(result("=-2^2"), 4);
    expect_number(result("=10%*200"), 20);
    expect_error(result("=0^-1"), "#DIV/0!");
    expect_error(result("=POWER(-2,0.5)"), "#NUM!");
    expect_number(result("=POWER(2,3)+SQRT(16)+SIGN(-9)+EXP(0)+LN(1)+LOG10(100)"), 14);
    expect_number(result("=INT(-1.2)+TRUNC(-1.2)+MOD(-5,3)+QUOTIENT(-7,3)"), -4);
    expect_number(result("=MOD(5,-3)"), -1);
    expect_number(result("=ROUND(1.005,2)"), 1.01);
    expect_number(result("=ROUNDUP(-1.21,1)"), -1.3);
    expect_number(result("=ROUNDDOWN(-1.29,1)"), -1.2);
    expect_number(result("=ROUNDUP(1.1,2)"), 1.1);
    expect_number(result("=ROUNDDOWN(0.29,2)"), 0.29);
    expect_number(result("=TRUNC(123,-1)"), 120);
    expect_boolean(result("=PI()>3"), true);
    expect_error(result("=SQRT(-1)"), "#NUM!");
    expect_error(result("=QUOTIENT(1,0)"), "#DIV/0!");
    expect_error(result("=ABS()"), "#VALUE!");
    expect_number(result("=COUNTBLANK(B1:B5)"), 2);
    expect_number(result("=PRODUCT(A1:A3)"), 40);
    expect_boolean(result("=AND(D2:D3,1)"), true);
    expect_boolean(result("=OR(D1:D3)"), true);
    expect_boolean(result("=XOR(D1:D3,TRUE,NOT(FALSE))"), true);
    expect_error(result("=OR(D3)"), "#VALUE!");
    expect_error(result("=AND(TRUE,1/0)"), "#DIV/0!");
    expect_number(result("=IFERROR(1/0,8)"), 8);
    expect_number(result("=IFERROR(9,A51)"), 9);
    expect_number(result("=IFNA(NA(),3)"), 3);
    expect_error(result("=IFNA(1/0,3)"), "#DIV/0!");
    expect_error(result("=IFERROR(A51,5)"), "#CYCLE!");
    expect_boolean(result("=AND(ISBLANK(B5),ISNUMBER(A1),ISTEXT(B4),ISLOGICAL(D1),ISERROR(NA()),ISERR(1/0),ISNA(NA()))"), true);
    expect_boolean(result("=ISBLANK(B4)"), false);
    expect_boolean(result("=ISERR(NA())"), false);
    expect_text(result("=CONCAT(B1:B5,1,TRUE)"), "First中末1TRUE");
    expect_number(result("=LEN(\"中😀a\")"), 3);
    expect_text(result("=LEFT(\"中😀a\",2)"), "中😀");
    expect_text(result("=RIGHT(\"中😀a\",2)"), "😀a");
    expect_text(result("=MID(\"中😀a\",2,1)"), "😀");
    expect_text(result("=MID(\"中😀a\",9,1)"), "");
    expect_text(result("=TRIM(\" a   中 \")"), "a 中");
    expect_text(result("=CLEAN(\"A\t中\")"), "A中");
    expect_boolean(result("=EXACT(\"ab\",\"AB\")"), false);
    expect_number(result("=FIND(\"中\",\"😀a中\",2)"), 3);
    expect_error(result("=FIND(\"a\",\"A\")"), "#VALUE!");
    expect_text(result("=REPT(\"中\",3)"), "中中中");
    expect_error(result("=REPT(\"中\",99999)"), "#VALUE!");
    expect_number(result("=VALUE(\" -5.25 \")"), -5.25);
    expect_number(result("=MATCH(4,A1:A3,0)"), 2);
    expect_number(result("=MATCH(4.5,A3:A1)"), 2);
    expect_number(result("=MATCH(2,E1:E3,-1)"), 2);
    expect_number(result("=MATCH(\"?\", B1:B3,0)"), 2);
    expect_number(result("=MATCH(1,F1:F2,0)"), 2);
    expect_number(result("=MATCH(TRUE,D1:D2,0)"), 2);
    expect_error(result("=MATCH(9,A1:A3,0)"), "#N/A");
    expect_text(result("=INDEX(A1:B3,2,2)"), "中");
    expect_text(result("=INDEX(A1:C1,3)"), "Apple");
    expect_text(result("=INDEX(A1:C1,,3)"), "Apple");
    expect_number(result("=INDEX(A3,1)"), 5);
    expect_error(result("=INDEX(A1:B3,4,1)"), "#REF!");
    expect_text(result("=VLOOKUP(5,A1:B3,2,FALSE)"), "末");
    expect_text(result("=VLOOKUP(4.5,A3:B1,2)"), "中");
    expect_error(result("=VLOOKUP(4,A1:B3,3,FALSE)"), "#REF!");
    expect_text(result("=HLOOKUP(\"app*\",A1:C2,2,FALSE)"), "apple");
    expect_text(result("=XLOOKUP(\"Apple\",C1:C3,B1:B3,A51)"), "First");
    expect_text(result("=XLOOKUP(\"Apple\",C1:C3,B1:B3,,0,-1)"), "中");
    expect_text(result("=XLOOKUP(3,A1:A3,B1:B3,,1)"), "中");
    expect_text(result("=XLOOKUP(3,A1:A3,B1:B3,,-1)"), "First");
    expect_text(result("=XLOOKUP(\"*EAR\",C1:C3,B1:B3,,2)"), "末");
    expect_number(result("=XLOOKUP(4,A1:A3,'其他 表'!A1:A3)"), 3);
    expect_error(result("=XLOOKUP(5,A1:A3,'其他 表'!A1:A3)"), "#DIV/0!");
    expect_text(result("=XLOOKUP(9,A1:A3,B1:B3,\"missing\")"), "missing");
    expect_text(result("=XLOOKUP(9,A1,A51,\"missing\")"), "missing");
    expect_error(result("=XLOOKUP(3,A1:A3,B1:B2)"), "#VALUE!");
    expect_error(result("=XLOOKUP(3,A1:A3,B1:B3)"), "#N/A");
    for (size_t i = 0; i < function_count(); ++i) {
        const FunctionInfo &info = function_info(i);
        assert(*info.signature && info.example[0] == '=');
        for (size_t j = 0; j < i; ++j) assert(strcmp(info.name, function_info(j).name));
        Value value = result(info.example);
        assert(value.kind != ValueKind::Error || !(value.text == "#NAME?"));
    }
}

static void test_financial_functions(void)
{
    Workbook book;
    assert(book.init());
    uint32_t id = book.active_id;
    auto result = [&](const char *formula) {
        set(book, id, 0, 0, formula);
        return evaluate(book, id, 0, 0);
    };
    auto expect_near = [](const Value &value, double expected) {
        assert(value.kind == ValueKind::Number);
        assert(fabs(value.number - expected) < 0.000001);
    };
    expect_near(result("=PMT(8%/12,10,10000)"), -1037.03208936);
    expect_near(result("=PMT(8%/12,10,10000,,1)"), -1030.16432718);
    expect_near(result("=PV(8%/12,10,PMT(8%/12,10,10000,50,1),50,1)"), 10000);
    expect_near(result("=FV(8%/12,10,PMT(8%/12,10,10000,50,1),10000,1)"), 50);
    expect_near(result("=PV(-10%,8,PMT(-10%,8,1000),0)"), 1000);
    expect_near(result("=PMT(1e-20,12,120)"), -10);
    expect_near(result("=PMT(100%,100000,200)"), -200);
    expect_number(result("=FV(100%,100,-100,100)"), -100);
    expect_number(result("=FV(100%,100000,-100,100)"), -100);
    expect_number(result("=PV(-50%,100000,-50,100)"), -100);
    expect_number(result("=PMT(0,10,100,25)"), -12.5);
    expect_number(result("=PV(0,10,-10,25)"), 75);
    expect_number(result("=FV(0,10,-10,-25)"), 125);
    expect_number(result("=FV(5%,0,-100,-25)"), 25);
    expect_error(result("=PV(-100%,10,1)"), "#NUM!");
    expect_error(result("=PMT(5%,0,100)"), "#DIV/0!");
    expect_error(result("=PMT(5%,10,100,0,2)"), "#NUM!");
    expect_error(result("=FV(100%,100000,-1)"), "#NUM!");
    expect_error(result("=PMT(5%,10,#REF!)"), "#REF!");
    expect_error(result("=PV(5%,10,\"invalid\")"), "#VALUE!");

    set(book, id, 0, 1, "110");
    set(book, id, 2, 1, "TRUE");
    set(book, id, 3, 1, "121", true);
    set(book, id, 4, 1, "=11^2");
    expect_near(result("=NPV(10%,B1:B5,133.1)"), 300);
    expect_near(result("=NPV(10%,B1,B2,B3,B4,B5,133.1)"), 300);
    expect_number(result("=NPV(-200%,10,20,30)"), -20);
    expect_number(result("=NPV(0,10,-10,0,50)"), 50);
    expect_error(result("=NPV(-100%,10)"), "#DIV/0!");
    expect_error(result("=NPV(\"bad rate\",10)"), "#VALUE!");
    expect_error(result("=NPV(NA(),10)"), "#N/A");
    expect_error(result("=NPV(0,B1:B1048577)"), "#REF!");
    expect_error(result("=NPV(0,B1048577)"), "#REF!");
    expect_error(result("=NPV(0,A1)"), "#CYCLE!");
    expect_number(result("=NPV(0,TRUE,\"50\",NA(),10)"), 10);
    set(book, id, 3, 1, "=1/0");
    expect_number(result("=NPV(0,B1:B5)"), 231);
    expect_number(result("=NPV(0,B4,10)"), 10);
}

static void test_conditional_aggregates(void)
{
    Workbook book;
    assert(book.init());
    const uint32_t id = book.active_id;
    const uint32_t input = add_sheet(book, "销售 明细");
    const char *status[] = {"Paid", "paid", "Pending", "Paid", "Paid late", "Paid"};
    const char *units[] = {"1", "=1+2", "7", "2", "=B4+2", "5"};
    const char *amount[] = {"=1/0", "=B2*10", "=1/0", "-10", "=B5*10", "missing"};
    for (int row = 0; row < 6; ++row) {
        set(book, input, row, 0, status[row]);
        set(book, input, row, 1, units[row]);
        set(book, input, row, 2, amount[row]);
    }
    set(book, input, 1, 3, "=\"\"");
    set(book, input, 2, 3, "note");
    set(book, input, 3, 3, "=-1");
    set(book, input, 0, 4, "TRUE");
    set(book, input, 1, 4, "1");
    set(book, input, 0, 5, "FALSE");
    set(book, input, 1, 5, "2");
    set(book, id, 0, 1, ">=2");
    auto result = [&](const char *formula) {
        set(book, id, 0, 0, formula);
        return evaluate(book, id, 0, 0);
    };
    expect_number(result("=COUNTIFS('销售 明细'!A6:A1,\"Paid*\",'销售 明细'!B1:B6,B1)"), 4);
    expect_number(result("=COUNTIFS('销售 明细'!A1:A6,\"<>Paid*\",'销售 明细'!B1:B6,B1)"), 1);
    expect_number(result("=SUMIFS('销售 明细'!C1:C6,'销售 明细'!A1:A6,\"Paid*\",'销售 明细'!B1:B6,B1)"), 60);
    expect_number(result("=AVERAGEIFS('销售 明细'!C1:C6,'销售 明细'!A1:A6,\"Paid*\",'销售 明细'!B1:B6,B1)"), 20);
    expect_number(result("=MINIFS('销售 明细'!C1:C6,'销售 明细'!A1:A6,\"Paid*\",'销售 明细'!B1:B6,B1)"), -10);
    expect_number(result("=MAXIFS('销售 明细'!C2:C6,'销售 明细'!A2:A6,\"Paid\")"), 30);
    expect_number(result("=MINIFS('销售 明细'!C2:C6,'销售 明细'!A2:A6,\"other\")"), 0);
    expect_number(result("=AVERAGEIF('销售 明细'!B1:B6,\">=4\")"), 16.0 / 3);
    expect_number(result("=AVERAGEIF('销售 明细'!A2,\"PAID\",'销售 明细'!C2)"), 30);
    expect_number(result("=AVERAGEIF('销售 明细'!A2:A6,\"PAID*\",'销售 明细'!C2)"), 20);
    expect_number(result("=AVERAGEIF('销售 明细'!B2:B3,\"=3\",'销售 明细'!C6:C2)"), 30);
    expect_number(result("=AVERAGEIF('销售 明细'!E1:E2,\">0\",'销售 明细'!B1)"), 3);
    expect_number(result("=AVERAGEIFS('销售 明细'!F1:F2,'销售 明细'!E1:E2,\">0\")"), 1);
    expect_number(result("=COUNTIF('销售 明细'!D1:D4,\"\")"), 2);
    expect_number(result("=COUNTIFS('销售 明细'!D1:D4,\"<>\")"), 2);
    expect_number(result("=COUNTIFS('销售 明细'!B1:B2,\">0\",'销售 明细'!D3:D4,\"<>\")"), 2);
    expect_number(result("=COUNTIFS('销售 明细'!A1:B2,\"<>\")"), 4);
    expect_number(result("=COUNTIF(5,\">0\")+SUMIF(5,\">0\",10)"), 11);
    expect_error(result("=SUMIFS('销售 明细'!C1:C6,'销售 明细'!A1:A6,\"Paid\")"), "#DIV/0!");
    expect_error(result("=COUNTIFS('销售 明细'!A1:B2,\"Paid\",'销售 明细'!B1:B4,\">0\")"), "#VALUE!");
    expect_error(result("=COUNTIFS('销售 明细'!A1:A6,\"Paid\",B1)"), "#VALUE!");
    expect_error(result("=SUMIFS('销售 明细'!C1:C6,'销售 明细'!A1:A6,\"Paid\",B1)"), "#VALUE!");
    expect_error(result("=COUNTIFS('销售 明细'!A1:A6,NA())"), "#N/A");
    expect_error(result("=COUNTIFS(Z1048577,\"Paid\")"), "#REF!");
    expect_error(result("=COUNTIFS(A1:A2,\">0\")"), "#CYCLE!");
    expect_error(result("=AVERAGEIF('销售 明细'!A1:A2,\"Paid\",B1048576)"), "#REF!");
    expect_error(result("=AVERAGEIFS('销售 明细'!C1:C6,'销售 明细'!A1:A6,\"none\")"), "#DIV/0!");

    set(book, input, 1, 1, "4");
    expect_number(result("=SUMIFS('销售 明细'!C1:C6,'销售 明细'!A1:A6,\"Paid*\",'销售 明细'!B1:B6,B1)"), 70);
}

static void test_calendar_functions(void)
{
    Workbook book;
    assert(book.init());
    const uint32_t id = book.active_id;
    auto result = [&](const char *formula) {
        set(book, id, 0, 0, formula);
        return evaluate(book, id, 0, 0);
    };
    expect_number(result("=DATE(1900,1,1)"), 1);
    expect_number(result("=DATE(1900,3,0)"), 60);
    expect_number(result("=DATE(1970,1,1)"), 25569);
    expect_number(result("=DATE(100,2,29)"), 36585);
    expect_boolean(result("=DATE(2024,0,31)=DATE(2023,12,31)"), true);
    expect_number(result("=DATE(9999,12,31)"), LastDateSerial);
    expect_error(result("=DATE(9999,12,32)"), "#NUM!");
    expect_error(result("=DATE(2026,1E15,-1E15)"), "#NUM!");
    expect_error(result("=DATE(1900,1)"), "#VALUE!");
    expect_number(result("=DATEVALUE(\"2024-02-29\")"), 45351);
    expect_error(result("=DATEVALUE(\"2100-02-29\")"), "#VALUE!");
    expect_error(result("=DATEVALUE(\"2024-2-29\")"), "#VALUE!");
    expect_number(result("=YEAR(\"2026-12-16\")"), 2026);
    expect_number(result("=MONTH(59.75)"), 2);
    expect_number(result("=DAY(60)"), 29);
    expect_number(result("=DAY(61)"), 1);
    expect_error(result("=YEAR(-1)"), "#NUM!");
    expect_number(result("=DAYS(\"2024-03-01\",\"2024-02-28\")"), 2);
    expect_number(result("=DAYS(DATE(2024,2,28),DATE(2024,3,1))"), -2);
    expect_number(result("=DAYS(1.75,1.25)"), 0.5);
    expect_number(result("=EDATE(DATE(2024,1,31),1.8)"), 45351);
    expect_number(result("=DAY(EDATE(DATE(2024,3,31),-1))"), 29);
    expect_number(result("=EOMONTH(DATE(2100,3,1),-1)-DATE(2100,2,1)"), 27);
    expect_number(result("=EOMONTH(DATE(9999,11,1),1)"), LastDateSerial);
    expect_error(result("=EDATE(DATE(2026,1,1),1E15)"), "#NUM!");
    expect_number(result("=WEEKDAY(DATE(2026,12,16),)"), 4);
    expect_number(result("=WEEKDAY(DATE(2026,12,16),2)"), 3);
    expect_number(result("=WEEKDAY(DATE(2026,12,16),3)"), 2);
    expect_number(result("=WEEKDAY(DATE(2026,12,16),13)"), 1);
    expect_number(result("=WEEKDAY(DATE(2026,12,16),17)"), 4);
    expect_error(result("=WEEKDAY(61,4)"), "#NUM!");
    expect_number(result("=TIME(24,720,0)"), 0.5);
    expect_number(result("=TIMEVALUE(\"12:00\")"), 0.5);
    expect_number(result("=TIMEVALUE(\"00:00:01\")"), 1.0 / 86400);
    expect_error(result("=TIMEVALUE(\"24:00:00\")"), "#VALUE!");
    expect_error(result("=TIMEVALUE(\"12:00:60\")"), "#VALUE!");
    expect_error(result("=TIME(32768,0,0)"), "#NUM!");
    expect_number(result("=HOUR(\"12:34:56\")"), 12);
    expect_number(result("=MINUTE(DATE(2026,12,16)+TIME(12,34,0))"), 34);
    expect_number(result("=SECOND(DATE(9999,12,31)+TIME(23,59,59))"), 59);
    expect_error(result("=SECOND(1/0)"), "#DIV/0!");

    set(book, id, 0, 0, "=TODAY()");
    set(book, id, 0, 1, "=NOW()");
    set(book, id, 0, 2, "=NOW()");
    assert(recalculate(book));
    const Value now = evaluate(book, id, 0, 1);
    assert(now.kind == ValueKind::Number && now.number > 0);
    expect_number(evaluate(book, id, 0, 0), floor(now.number));
    expect_number(evaluate(book, id, 0, 2), now.number);

    Style style;
    style.format = NumberFormat::Date;
    assert(format_value(Value::numeric(60), style) == "1900-02-29");
    assert(format_value(Value::numeric(45351.5), style) == "2024-02-29");
    assert(format_value(Value::numeric(-1), style) == "#####");
    style.format = NumberFormat::Time;
    assert(format_value(Value::numeric(45351.5), style) == "12:00:00");
    assert(format_value(Value::string("text"), style) == "text");
}

int main(void)
{
    test_operators_literals_and_errors();
    test_sumif_uses_evaluated_sum_range_values();
    test_sumif_propagates_errors_from_sum_range();
    test_countif_escaped_wildcard_does_not_match_empty_text();
    test_references_functions_and_lazy_if();
    test_cache_invalidation_and_cycles();
    test_translation_and_structural_reference_rewrites();
    test_quote_safe_sheet_rename_and_delete();
    test_recalculate_progress_and_long_dependency_chain();
    test_office_functions();
    test_financial_functions();
    test_conditional_aggregates();
    test_calendar_functions();
    puts("ok - ReliefExcel formula evaluation, functions, caches and references");
    return 0;
}
