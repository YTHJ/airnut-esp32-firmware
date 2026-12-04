#pragma once

#include <stdint.h>

void displayInit();
void displayStart();

void displayWake();
void displaySetPage(int page);
int  displayGetPage();
void displayNextPage(int dir);
