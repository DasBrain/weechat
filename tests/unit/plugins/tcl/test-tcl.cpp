/*
 * SPDX-FileCopyrightText: 2026 Johannes Kuhn <git@dasbrain.pw>
 * SPDX-FileCopyrightText: 2027 Sébastien Helleu <flashcode@flashtux.org>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Test Tcl plugin functions */

#include "CppUTest/TestHarness.h"

#include "tests.h"
#include "tests-record.h"

extern "C"
{
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcl.h>
#include "src/core/weechat.h"
#include "src/core/core-config-file.h"
#include "src/core/core-hook.h"
#include "src/core/core-string.h"
#include "src/plugins/weechat-plugin.h"
#include "src/plugins/plugin-script.h"
#include "src/plugins/tcl/weechat-tcl.h"

/* Functions of Tcl < 8.6.11 have other names. */
#if (TCL_MAJOR_VERSION < 9) && !defined(Tcl_GetParent)
#define Tcl_GetParent Tcl_GetMaster
#define Tcl_GetChild Tcl_GetSlave
#endif

extern Tcl_Interp *tcl_root_interp;
extern unsigned long tcl_interp_count;
extern struct t_plugin_script *tcl_script_eval;
extern struct t_plugin_script *weechat_tcl_search_script_with_command (const char *command);
extern int weechat_tcl_root_interp_init (void);
extern struct t_plugin_script *weechat_tcl_load (const char *filename,
                                                 const char *code);
extern void weechat_tcl_unload (struct t_plugin_script *script);
extern struct t_config_option *tcl_config_look_eval_keep_context;
extern char *weechat_tcl_info_eval_cb (const void *pointer, void *data,
                                       const char *info_name,
                                       const char *arguments);
}

#define TEST_TCL_SCRIPT(__name)                                         \
    "weechat::register " __name " test 1.0 GPL3 test {} {}\n"

/* Eval script when the signal "tcl_script_unloaded" is received. */
struct t_plugin_script *test_tcl_signal_script_eval = NULL;
int test_tcl_signal_count = 0;

TEST_GROUP(Tcl)
{
};

/*
 * Callback for signal "tcl_script_unloaded".
 */

int
test_tcl_signal_unloaded_cb (const void *pointer, void *data,
                             const char *signal, const char *type_data,
                             void *signal_data)
{
    /* Make C++ compiler happy. */
    (void) pointer;
    (void) data;
    (void) signal;
    (void) type_data;
    (void) signal_data;

    test_tcl_signal_script_eval = tcl_script_eval;
    test_tcl_signal_count++;

    return WEECHAT_RC_OK;
}

/*
 * Tcl command "test_root": evaluate code in the root interpreter, like the
 * extension "Thread" does with the code sent by other threads.
 */

int
test_tcl_root_cmd (ClientData client_data, Tcl_Interp *interp,
                   int objc, Tcl_Obj *const objv[])
{
    int rc;

    /* Make C++ compiler happy. */
    (void) client_data;

    if (objc != 2)
        return TCL_ERROR;

    rc = Tcl_EvalObjEx (tcl_root_interp, objv[1], TCL_EVAL_GLOBAL);
    Tcl_SetObjResult (interp, Tcl_GetObjResult (tcl_root_interp));

    return rc;
}

/*
 * Test functions:
 *   weechat_tcl_interp_new
 */

TEST(Tcl, InterpNew)
{
    struct t_plugin_script *script;
    char name[64];

    CHECK(tcl_root_interp);

    /* Script interpreter is a child with a generated name. */
    script = weechat_tcl_load ("/path/to/test_tcl_script.tcl",
                               TEST_TCL_SCRIPT("test_tcl_script"));
    CHECK(script);
    POINTERS_EQUAL(tcl_root_interp,
                   Tcl_GetParent ((Tcl_Interp *)script->interpreter));
    snprintf (name, sizeof (name), "__weechat_script%lu", tcl_interp_count);
    POINTERS_EQUAL(script->interpreter,
                   Tcl_GetChild (tcl_root_interp, name));
    weechat_tcl_unload (script);
    POINTERS_EQUAL(NULL, Tcl_GetChild (tcl_root_interp, name));
}

/*
 * Test functions:
 *   weechat_tcl_redirect_output
 *   weechat_tcl_search_script_with_command
 *   weechat_tcl_eval_in_script
 *   weechat_tcl_is_thread_errorproc
 *   weechat_tcl_root_unknown
 */

TEST(Tcl, RootUnknown)
{
    struct t_plugin_script *script1, *script2;

    script1 = weechat_tcl_load (
        "/path/to/test_tcl_script1.tcl",
        TEST_TCL_SCRIPT("test_tcl_script1")
        "proc test_both {} { return script1 }\n"
        "proc test_first {value} {\n"
        "  weechat::print {} \"first: $value\"\n"
        "  return \"result $value\"\n"
        "}\n"
        "proc test_error {args} { error {this is an error} {} {MY CODE} }\n");
    CHECK(script1);
    script2 = weechat_tcl_load (
        "/path/to/test_tcl_script2.tcl",
        TEST_TCL_SCRIPT("test_tcl_script2")
        "proc test_both {} { return script2 }\n");
    CHECK(script2);

    /* Search script with a command. */
    POINTERS_EQUAL(NULL, tcl_script_running);
    POINTERS_EQUAL(NULL,
                   weechat_tcl_search_script_with_command ("test_unknown"));
    POINTERS_EQUAL(script1,
                   weechat_tcl_search_script_with_command ("test_first"));
    POINTERS_EQUAL(script1,
                   weechat_tcl_search_script_with_command ("test_both"));
    /* Script being executed: searched first. */
    tcl_script_running = script2;
    POINTERS_EQUAL(script1,
                   weechat_tcl_search_script_with_command ("test_first"));
    POINTERS_EQUAL(script2,
                   weechat_tcl_search_script_with_command ("test_both"));

    /* Command of another script, the script being executed is restored. */
    record_start ();
    LONGS_EQUAL(TCL_OK, Tcl_Eval (tcl_root_interp, "test_first {a b}"));
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "", "first: a b", NULL);
    STRCMP_EQUAL("result a b", Tcl_GetStringResult (tcl_root_interp));
    POINTERS_EQUAL(script2, tcl_script_running);
    LONGS_EQUAL(0, script1->running);
    LONGS_EQUAL(0, script2->running);

    /* Command of the script being executed. */
    LONGS_EQUAL(TCL_OK, Tcl_Eval (tcl_root_interp, "test_both"));
    STRCMP_EQUAL("script2", Tcl_GetStringResult (tcl_root_interp));
    POINTERS_EQUAL(script2, tcl_script_running);
    tcl_script_running = NULL;

    /* Error in the command. */
    LONGS_EQUAL(TCL_ERROR, Tcl_Eval (tcl_root_interp, "test_error"));
    STRCMP_EQUAL("this is an error", Tcl_GetStringResult (tcl_root_interp));
    STRCMP_EQUAL("MY CODE", Tcl_GetVar (tcl_root_interp, "::errorCode", 0));

    /* Command not found. */
    LONGS_EQUAL(TCL_ERROR, Tcl_Eval (tcl_root_interp, "test_unknown 1 2"));
    STRCMP_EQUAL("invalid command name \"test_unknown\"",
                 Tcl_GetStringResult (tcl_root_interp));

    /* Error procedure of threads: error displayed, but not returned. */
    record_start ();
    LONGS_EQUAL(TCL_OK,
                Tcl_Eval (tcl_root_interp, "test_unknown tid0x1234 {err 1}"));
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "=!=",
                     "tcl: unable to run function \"test_unknown\": "
                     "invalid command name \"test_unknown\"",
                     NULL);
    RECORD_CHECK_MSG("core.weechat", "=!=", "tcl: error: err 1", NULL);
    STRCMP_EQUAL("", Tcl_GetStringResult (tcl_root_interp));
    record_start ();
    LONGS_EQUAL(TCL_OK,
                Tcl_Eval (tcl_root_interp, "test_error tid0x1234 {err 2}"));
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "=!=",
                     "tcl: unable to run function \"test_error\": "
                     "this is an error",
                     NULL);
    RECORD_CHECK_MSG("core.weechat", "=!=", "tcl: error: err 2", NULL);

    /* Background error. */
    record_start ();
    LONGS_EQUAL(TCL_OK, Tcl_Eval (tcl_root_interp, "bgerror {err 3}"));
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "=!=", "tcl: error: err 3", NULL);

    /* Commands of the Tcl library, used by the root interpreter. */
    POINTERS_EQUAL(NULL,
                   weechat_tcl_search_script_with_command ("::tcl::test"));
    LONGS_EQUAL(TCL_OK, Tcl_Eval (tcl_root_interp,
                                  "clock format 0 -gmt 1 -format %Y-%m-%d"));
    STRCMP_EQUAL("1970-01-01", Tcl_GetStringResult (tcl_root_interp));
    LONGS_EQUAL(TCL_OK, Tcl_Eval (tcl_root_interp, "auto_load parray"));
    STRCMP_EQUAL("1", Tcl_GetStringResult (tcl_root_interp));

    /* Output of the root interpreter is displayed. */
    record_start ();
    LONGS_EQUAL(TCL_OK, Tcl_Eval (tcl_root_interp, "puts {test output}"));
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (?): test output", NULL);

    weechat_tcl_unload (script1);
    weechat_tcl_unload (script2);
}

/*
 * Test functions:
 *   weechat_tcl_exec
 *   weechat_tcl_search_script_with_command
 *   weechat_tcl_output_buffer
 *   weechat_tcl_output_flush
 */

TEST(Tcl, RootScriptRunning)
{
    struct t_plugin_script *script1, *script2;
    char *old_keep_context, *output;
    int *rc;

    script1 = weechat_tcl_load (
        "test_tcl_script1.tcl",
        TEST_TCL_SCRIPT("test_tcl_script1")
        "proc who {} { return script1 }\n"
        "proc run {} {\n"
        "    weechat::hook_signal_send test_tcl_root string {}\n"
        "    puts \"after: [test_root who]\"\n"
        "    return 0\n"
        "}\n");
    CHECK(script1);
    script2 = weechat_tcl_load (
        "test_tcl_script2.tcl",
        TEST_TCL_SCRIPT("test_tcl_script2")
        "proc who {} { return script2 }\n"
        "proc signal_cb {data signal signal_data} {\n"
        "    puts \"nested: [test_root who]\"\n"
        "    test_root {puts -nonewline root_output}\n"
        "    return 0\n"
        "}\n"
        "weechat::hook_signal test_tcl_root signal_cb {}\n");
    CHECK(script2);
    Tcl_CreateObjCommand ((Tcl_Interp *)script1->interpreter, "test_root",
                          &test_tcl_root_cmd, NULL, NULL);
    Tcl_CreateObjCommand ((Tcl_Interp *)script2->interpreter, "test_root",
                          &test_tcl_root_cmd, NULL, NULL);

    /* Function of script2 executed by a function of script1. */
    record_start ();
    rc = (int *)weechat_tcl_exec (script1, WEECHAT_SCRIPT_EXEC_INT,
                                  "run", NULL, NULL);
    record_stop ();
    CHECK(rc);
    free (rc);
    POINTERS_EQUAL(NULL, tcl_script_running);
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script2): nested: script2",
                     NULL);
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script2): root_output",
                     NULL);
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script1): after: script1",
                     NULL);

    /* Eval script: searched first, output of root interpreter is returned. */
    old_keep_context = strdup (
        (CONFIG_BOOLEAN(tcl_config_look_eval_keep_context)) ? "on" : "off");
    config_file_option_set (tcl_config_look_eval_keep_context, "on", 1);
    output = weechat_tcl_info_eval_cb (NULL, NULL, "tcl_eval",
                                       "proc who {} { return eval }");
    STRCMP_EQUAL("", output);
    free (output);
    CHECK(tcl_script_eval);
    Tcl_CreateObjCommand ((Tcl_Interp *)tcl_script_eval->interpreter,
                          "test_root", &test_tcl_root_cmd, NULL, NULL);
    output = weechat_tcl_info_eval_cb (
        NULL, NULL, "tcl_eval",
        "test_root {puts -nonewline \"root: [who]\"}");
    STRCMP_EQUAL("root: eval", output);
    free (output);
    POINTERS_EQUAL(NULL, tcl_script_running);
    weechat_tcl_unload (tcl_script_eval);
    POINTERS_EQUAL(NULL, tcl_script_eval);
    config_file_option_set (tcl_config_look_eval_keep_context,
                            old_keep_context, 1);
    free (old_keep_context);

    /* Error when loading a script: no script is being executed. */
    POINTERS_EQUAL(NULL,
                   weechat_tcl_load ("test_tcl_script3.tcl",
                                     TEST_TCL_SCRIPT("test_tcl_script3")
                                     "error test\n"));
    POINTERS_EQUAL(NULL, tcl_script_running);

    weechat_tcl_unload (script1);
    weechat_tcl_unload (script2);
}

/*
 * Test functions:
 *   weechat_tcl_script_search_interp
 */

TEST(Tcl, ScriptSearchInterp)
{
    struct t_plugin_script *script, *script2;
    struct t_hook *ptr_hook;
    Tcl_Interp *other_interp;
    int *rc;

    script = weechat_tcl_load (
        "test_tcl_script.tcl",
        TEST_TCL_SCRIPT("test_tcl_script")
        "proc run_update {} { update; return 0 }\n");
    CHECK(script);
    script2 = weechat_tcl_load ("test_tcl_script2.tcl",
                                TEST_TCL_SCRIPT("test_tcl_script2"));
    CHECK(script2);

    POINTERS_EQUAL(script,
                   weechat_tcl_script_search_interp (
                       (Tcl_Interp *)script->interpreter));
    POINTERS_EQUAL(script2,
                   weechat_tcl_script_search_interp (
                       (Tcl_Interp *)script2->interpreter));

    /* Interpreter which is not used by a script. */
    other_interp = Tcl_CreateInterp ();
    POINTERS_EQUAL(NULL, weechat_tcl_script_search_interp (other_interp));
    Tcl_DeleteInterp (other_interp);

    /*
     * Tcl timer of script2 run by command "update" in a function of script:
     * the hook created and the output belong to script2.
     */
    LONGS_EQUAL(TCL_OK,
                Tcl_Eval ((Tcl_Interp *)script2->interpreter,
                          "after 0 {\n"
                          "    weechat::hook_timer 3600000 0 1 cb {}\n"
                          "    puts test_tcl_output\n"
                          "}"));
    record_start ();
    rc = (int *)weechat_tcl_exec (script, WEECHAT_SCRIPT_EXEC_INT,
                                  "run_update", NULL, NULL);
    record_stop ();
    CHECK(rc);
    LONGS_EQUAL(0, *rc);
    free (rc);
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script2): "
                     "test_tcl_output",
                     NULL);
    for (ptr_hook = weechat_hooks[HOOK_TYPE_TIMER]; ptr_hook;
         ptr_hook = ptr_hook->next_hook)
    {
        if (ptr_hook->subplugin
            && (strcmp (ptr_hook->subplugin, "test_tcl_script2") == 0))
            break;
    }
    CHECK(ptr_hook);
    POINTERS_EQUAL(script2, ptr_hook->callback_pointer);

    weechat_tcl_unload (script2);
    weechat_tcl_unload (script);
}

/*
 * Test functions:
 *   weechat_tcl_load
 *   weechat_tcl_api_register
 */

TEST(Tcl, Register)
{
    struct t_plugin_script *script;
    Tcl_Interp *interp;

    /* Script not registered. */
    POINTERS_EQUAL(NULL,
                   weechat_tcl_load ("test_tcl_script.tcl", "set x 1\n"));

    /* Error after register: the script is removed. */
    POINTERS_EQUAL(NULL,
                   weechat_tcl_load ("test_tcl_script.tcl",
                                     TEST_TCL_SCRIPT("test_tcl_script")
                                     "error test\n"));
    POINTERS_EQUAL(NULL, plugin_script_search (tcl_scripts,
                                               "test_tcl_script"));

    /* Script registered twice: second register is ignored. */
    script = weechat_tcl_load ("test_tcl_script.tcl",
                               TEST_TCL_SCRIPT("test_tcl_script"));
    CHECK(script);
    STRCMP_EQUAL("test_tcl_script.tcl", script->filename);
    interp = (Tcl_Interp *)script->interpreter;
    POINTERS_EQUAL(NULL, Tcl_GetAssocData (interp, TCL_ASSOC_FILENAME, NULL));
    LONGS_EQUAL(TCL_ERROR,
                Tcl_Eval (interp, TEST_TCL_SCRIPT("test_tcl_script_other")));
    POINTERS_EQUAL(NULL, plugin_script_search (tcl_scripts,
                                               "test_tcl_script_other"));
    POINTERS_EQUAL(script, weechat_tcl_script_search_interp (interp));

    weechat_tcl_unload (script);
    POINTERS_EQUAL(NULL, plugin_script_search (tcl_scripts,
                                               "test_tcl_script"));
}

/*
 * Test functions:
 *   weechat_tcl_unload
 */

TEST(Tcl, Unload)
{
    struct t_plugin_script *script;
    struct t_hook *hook;
    char *old_keep_context, *output;

    /* API functions and output in a close callback called by the unload. */
    script = weechat_tcl_load (
        "test_tcl_script.tcl",
        TEST_TCL_SCRIPT("test_tcl_script")
        "proc close_cb {data buffer} {\n"
        "    puts \"close [weechat::buffer_get_string $buffer name]\"\n"
        "    return 0\n"
        "}\n"
        "weechat::buffer_new test_tcl_buffer {} {} close_cb {}\n");
    CHECK(script);
    record_start ();
    weechat_tcl_unload (script);
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script): "
                     "close test_tcl_buffer",
                     NULL);

    /* Same callback, when the script is removed after an error in its code. */
    record_start ();
    POINTERS_EQUAL(NULL,
                   weechat_tcl_load (
                       "test_tcl_script.tcl",
                       TEST_TCL_SCRIPT("test_tcl_script")
                       "proc close_cb {data buffer} {\n"
                       "    puts \"close [weechat::buffer_get_string $buffer "
                       "name]\"\n"
                       "    return 0\n"
                       "}\n"
                       "weechat::buffer_new test_tcl_buffer {} {} close_cb {}\n"
                       "error test\n"));
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script): "
                     "close test_tcl_buffer",
                     NULL);

    /*
     * Unload of the eval script: it must not be used any more when the signal
     * is sent, a callback of another script is executed.
     */
    script = weechat_tcl_load (
        "test_tcl_script.tcl",
        TEST_TCL_SCRIPT("test_tcl_script")
        "proc signal_cb {data signal signal_data} {\n"
        "    puts \"unloaded $signal_data\"\n"
        "    return 0\n"
        "}\n"
        "weechat::hook_signal tcl_script_unloaded signal_cb {}\n");
    CHECK(script);
    old_keep_context = strdup (
        (CONFIG_BOOLEAN(tcl_config_look_eval_keep_context)) ? "on" : "off");
    config_file_option_set (tcl_config_look_eval_keep_context, "off", 1);
    test_tcl_signal_script_eval = script;
    test_tcl_signal_count = 0;
    hook = hook_signal (NULL, "tcl_script_unloaded",
                        &test_tcl_signal_unloaded_cb, NULL, NULL);
    record_start ();
    output = weechat_tcl_info_eval_cb (NULL, NULL, "tcl_eval", "puts result");
    record_stop ();
    unhook (hook);
    STRCMP_EQUAL("result", output);
    free (output);
    LONGS_EQUAL(1, test_tcl_signal_count);
    POINTERS_EQUAL(NULL, test_tcl_signal_script_eval);
    POINTERS_EQUAL(NULL, tcl_script_eval);
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script): "
                     "unloaded " WEECHAT_SCRIPT_EVAL_NAME,
                     NULL);
    config_file_option_set (tcl_config_look_eval_keep_context,
                            old_keep_context, 1);
    free (old_keep_context);
    weechat_tcl_unload (script);
}

/*
 * Test functions:
 *   weechat_tcl_output_buffer
 *   weechat_tcl_output_flush
 *   weechat_tcl_output_free_cb
 */

TEST(Tcl, Output)
{
    struct t_plugin_script *script, *script2;
    Tcl_Interp *interp, *interp2;
    char *old_keep_context, *output;
    int i;

    script = weechat_tcl_load ("test_tcl_script.tcl",
                               TEST_TCL_SCRIPT("test_tcl_script"));
    CHECK(script);
    interp = (Tcl_Interp *)script->interpreter;
    script2 = weechat_tcl_load ("test_tcl_script2.tcl",
                                TEST_TCL_SCRIPT("test_tcl_script2"));
    CHECK(script2);
    interp2 = (Tcl_Interp *)script2->interpreter;

    /* Line not ended in a script, output of another script. */
    record_start ();
    LONGS_EQUAL(TCL_OK, Tcl_Eval (interp, "puts -nonewline part1"));
    LONGS_EQUAL(TCL_OK, Tcl_Eval (interp2, "puts line2"));
    LONGS_EQUAL(TCL_OK, Tcl_Eval (interp, "puts { end}"));
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script2): line2", NULL);
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script): part1 end", NULL);

    /* Line not ended when the script is unloaded. */
    record_start ();
    LONGS_EQUAL(TCL_OK, Tcl_Eval (interp2, "puts -nonewline pending"));
    weechat_tcl_unload (script2);
    record_stop ();
    RECORD_CHECK_MSG("core.weechat", "",
                     "tcl: stdout/stderr (test_tcl_script2): pending", NULL);

    weechat_tcl_unload (script);

    /* Output of eval returned by info "tcl_eval", with and without context. */
    old_keep_context = strdup (
        (CONFIG_BOOLEAN(tcl_config_look_eval_keep_context)) ? "on" : "off");
    for (i = 0; i < 2; i++)
    {
        config_file_option_set (tcl_config_look_eval_keep_context,
                                (i == 0) ? "on" : "off", 1);
        output = weechat_tcl_info_eval_cb (NULL, NULL, "tcl_eval",
                                           "puts -nonewline result");
        STRCMP_EQUAL("result", output);
        free (output);
    }
    config_file_option_set (tcl_config_look_eval_keep_context,
                            old_keep_context, 1);
    free (old_keep_context);
}

/*
 * Test functions:
 *   weechat_tcl_root_interp_init
 */

TEST(Tcl, RootInterpInit)
{
    Tcl_Interp *root_interp;

    root_interp = tcl_root_interp;
    CHECK(root_interp);

    /* Root interpreter already created: it is used again. */
    LONGS_EQUAL(1, weechat_tcl_root_interp_init ());
    POINTERS_EQUAL(root_interp, tcl_root_interp);

    /* No root interpreter: a new one is created. */
    tcl_root_interp = NULL;
    LONGS_EQUAL(1, weechat_tcl_root_interp_init ());
    CHECK(tcl_root_interp);
    CHECK(tcl_root_interp != root_interp);
    Tcl_DeleteInterp (tcl_root_interp);

    tcl_root_interp = root_interp;
}
