#define main original_compiler_main
#include "../src/main.c"
#undef main
static void dump(Node *node) {
    if(!node) { puts("Z"); return; }
    printf("N:%d,%d,%ld,%" PRIu64 ",%d,%d,%d,%d,%d,%d,%d,%d,%d,%ld,\n",node->kind,node->type,
        node->val,node->number,node->slot,node->span.line,node->span.col,node->span.len,
        node->function?node->function->identifier:-1,node->member?node->member->type:-1,
        node->member?node->member->offset:-1,node->variant?node->variant->type:-1,
        node->variant?node->variant->tag:-1,node->literal_next?node->literal_next->val:-1);
    printf("B:");
    if(node->literal) for(long i=0;i<node->literal->val;i++)
        printf("%02x",(unsigned char)node->literal->text[i]);
    putchar('\n');
    dump(node->lhs); dump(node->rhs); dump(node->alternative); dump(node->next);
    puts("C");
    for(Cleanup *item=node->cleanup;item;item=item->next) dump(item->call);
    puts("E");
}
int main(int argc,char **argv) {
    ast_arena=arena_new(1<<20);
#ifdef PROBE_LOADER
    const char *input=NULL,*output=NULL;
    parse_options(argc,argv,&input,&output);
    load_project(input);
#else
    if(argc!=2) return 2;
    const char *mode=getenv("KLIN_SELFHOST_PARSER_MODE");
    release_mode=mode && *mode=='r'; library_mode=mode && *mode=='l';
    src_file=argv[1]; src=read_file(ast_arena,src_file);
    lex();
#endif
    Node *root=parse_program();
    printf("S:%d,%d,%d,%d,%d,%d,%d,%d,\n",declaration_mode,c_runtime,ntypes,
           peak_bytes,frame_used,nsyms,next_string,next_loop);
    dump(root);
    for(Function *f=functions;f;f=f->next) {
        printf("F:%d,%d,%d,%d,%d,\n",f->identifier,f->result,f->frame_slots,f->return_slot,f->stack_bytes);
        dump(f->body);
    }
#ifdef PROBE_LOADER
    for(Module *unit=modules;unit;unit=unit->next)
        printf("M:%s,%d,%d,%d,\n",unit->name,unit->token_start,unit->token_end,unit->state);
#endif
    arena_free(ast_arena);
    return 0;
}
