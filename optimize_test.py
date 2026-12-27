import argparse
import subprocess
import os
import sys
import tempfile

def execute(command):
    # return subprocess.run(command, capture_output=True, text=True)
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode and result.stderr:
        print(result.stderr, file=sys.stderr, end="")
    return result

# def execute_with_stdin_out(command):
#     return os.system(command)%255
def execute_with_stdin_out(executable, stdin, testout):
    # 直接读取退出码，避免 shell 编码使返回 255 的程序被误判为返回 0。
    with open(stdin if stdin != "none" else os.devnull) as data, open(testout, "w") as out:
        return subprocess.run(["timeout", "1", executable], stdin=data, stdout=out,
                              stderr=subprocess.DEVNULL).returncode

def check_file(file1,file2):
    try:
        result = execute(["diff","--strip-trailing-cr",file1,file2,"-b"])
    except Exception as e:
        print("\033[91mUnknown Error on \033[0m"+file1+", \033[91mPlease check your output file\033[0m")
        return 1
    else:
        # print(result)
        return result.returncode

def add_returncode(file,ret):
    need_newline = False
    with open(file, "r") as f:
        try:
            content = f.read()
        except Exception as e:
            print("\033[91mUnknown Error on \033[0m"+file+", \033[91mPlease check your output file\033[0m")
            return False
        else:
            if len(content) > 0:
                if not content.endswith("\n"):
                    need_newline = True

    with open(file, "a+") as f:
        if need_newline:
            f.write("\n")
        f.write(str(ret))
        f.write("\n")
    return False

# 测试用例的返回值的不要为124或139，否则会导致测试程序误判

def execute_ir(input,output,opt,stdin,stdout,testout):
    result = execute(["timeout","10","./bin/compiler","-llvm","-o",output,opt,input])
    if(result.returncode != 0):
        print("\033[93mCompile Error on \033[0m"+input)
        return 0
    
    # result = execute(["clang-15",output,"-c","-o","tmp.o","-w"])
    # 每个用例使用自己的临时目录，避免覆盖仓库根目录已有的 a.out 和 tmp.o。
    obj, executable = testout + ".o", testout + ".bin"
    result = execute(["clang-15", output, "-c", "-o", obj, "-w"])
    if(result.returncode != 0):
        print("\033[93mOutPut Error on \033[0m"+input)
        return 0
        
    # result = execute(["clang-15","-static","tmp.o","lib/libsysy_x86.a"])
    result = execute(["clang-15", "-static", obj, "lib/libsysy_x86.a", "-o", executable])
    if(result.returncode != 0):
        # result = execute(["rm","-rf","tmp.o"])
        print("\033[93mLink Error on \033[0m"+input)
        return 0
    
    # execute(["rm","-rf","tmp.o"])
    # result = 0
    # if(stdin=="none"):
    #     result = execute_with_stdin_out("timeout 1 ./a.out > "+testout + " 2>/dev/null")
    # else:
    #     result = execute_with_stdin_out("timeout 1 ./a.out < "+stdin+" > "+testout + " 2>/dev/null")
    result = execute_with_stdin_out(executable, stdin, testout)
    if(result == 124):
        print("\033[93mTime Limit Execced on \033[0m"+input)
        return 0
    # elif(result == 139):
    elif result in (139, -11):
        print("\033[95mRunTime Error on \033[0m"+input)
        return 0
    
    add_returncode(testout,result)
    
    if(check_file(testout,stdout)==0):
        print("\033[92mCorrect Answer on \033[0m"+input)
        return 1
    else:
        print("\033[91mWrong Answer on \033[0m"+input)
        return 0

# input_folders = ["basic_mem2reg","mem2reg","eliUnreachablebb"]
# 三组基础用例加上已实现的标量 CSE。指令数量和跨分支复用由 lab4/run_tests.py cse 检查。
input_folders = ["basic_mem2reg", "mem2reg", "eliUnreachablebb", "scalar_cse"]
output_folder = "test_output"
opt_arg = "-O1"

# 新检出时生成的词法、语法文件和编译器都不在仓库中。先串行生成头文件，再增量编译。
os.chdir(os.path.dirname(os.path.realpath(__file__)))
os.makedirs(output_folder, exist_ok=True)
if not os.path.isfile("bin/compiler"):
    print("首次构建编译器，请稍候…", flush=True)
subprocess.run(["make", "-s", "lexer"], check=True)
subprocess.run(["make", "-s", "-j4", "all"], check=True, stdout=subprocess.DEVNULL)
failed = False

for input_name in input_folders: 
    input_folder = "testcase/optimize/" + input_name   
    for file in os.listdir(input_folder):
        if(file.endswith(".sy")):
            name = file.split(".")[0]
            input = name+".in"
            output = name+".out"
            # if(os.path.exists(input_folder + '/' + name + ".in")):
            #     execute_ir(input_folder+'/'+file, output_folder+'/'+name+".ll", opt_arg, input_folder+'/'+input, input_folder+'/'+output, "tmp.out")
            # else:
            #     execute_ir(input_folder+'/'+file, output_folder+'/'+name+".ll", opt_arg, "none", input_folder+'/'+output, "tmp.out")
            stdin = os.path.join(input_folder, input)
            ir = os.path.join(output_folder, name + ".ll")
            with tempfile.TemporaryDirectory(dir=output_folder) as work:
                passed = execute_ir(os.path.join(input_folder, file), ir, opt_arg,
                                    stdin if os.path.exists(stdin) else "none",
                                    os.path.join(input_folder, output), os.path.join(work, "tmp.out"))
            # 编译失败时本轮没有可供验收的 IR。跳过后续检查，避免读取旧文件或掩盖原始报错。
            if not passed:
                failed = True
                continue
            if(input_name=="eliUnreachablebb"):
                result_ll = name + ".ll"
                stats = os.stat(output_folder+"/"+result_ll)
                if(stats.st_size > 8000):
                    failed = True
                    print("\033[91mOptimize Test Failed on\033[0m"+file)    
                else:
                    print("\033[92mOptimize Test Passed on \033[0m"+file)   
            if(input_name=="basic_mem2reg"):
                result_ll = name + ".ll"
                is_alloca=0
                with open(output_folder+"/"+result_ll) as res:
                    try:
                        resfile = res.readlines()
                    except Exception as e:
                        failed = True
                        print("\033[91mUnknown Error on \033[0m"+result_ll+", \033[91mPlease check your output file\033[0m")
                    else:
                        for line in resfile:
                            if "alloca" in line:
                                failed = True
                                print("\033[91mOptimize Test Failed on \033[0m"+file)
                                is_alloca=1
                                break  
                        if(is_alloca==0):
                            print("\033[92mOptimize Test Passed on \033[0m"+file)  
    
# os.system("rm tmp.out")
# os.system("rm a.out")
if failed:
    sys.exit(1)
