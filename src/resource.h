/* resource.h - control / menu IDs shared between ui.c and the .rc. */
#ifndef RESOURCE_H
#define RESOURCE_H

#define IDC_CHAT        1001   /* RichEdit: transcript */
#define IDC_INPUT       1002   /* RichEdit/Edit: user input */
#define IDC_SEND        1003   /* Send button */
#define IDC_PROVIDER    1004   /* provider combo box */
#define IDC_STATUS      1005   /* status bar */

#define IDM_SETTINGS    2001
#define IDM_NEWCHAT     2002
#define IDM_EXIT        2003
#define IDM_INSECURE    2004
#define IDM_ABOUT       2005

/* settings dialog */
#define IDD_SETTINGS    3000
#define IDC_SET_PROV    3001
#define IDC_SET_LABEL   3002
#define IDC_SET_HOST    3003
#define IDC_SET_PORT    3004
#define IDC_SET_PATH    3005
#define IDC_SET_MODEL   3006
#define IDC_SET_KEY     3007
#define IDC_SET_STREAM  3008
#define IDC_SET_SAVE    3009

#endif /* RESOURCE_H */
