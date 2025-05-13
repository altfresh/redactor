__attribute__((import_module("env"), import_name("Print"))) void Print(void *Str);

void Example(char *Dest)
{
    Print("Yo from web assembly!");
}