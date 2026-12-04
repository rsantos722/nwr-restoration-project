// Exports a Ghidra program's functions, symbols, strings, imports and exports to CSV.
// Usage (headless post-script):
//   ExportAnalysis.java <output-dir> [decompile-targets.txt]
//
// decompile-targets.txt lists one function entry address (hex, optional 0x) or
// exact function name per line.  Decompiled C is written to
// <output-dir>/decompiled/<address>_<name>.c.
//
// @category NWR

import java.io.BufferedWriter;
import java.io.File;
import java.io.FileWriter;
import java.io.IOException;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.data.DataType;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.DataIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.program.model.listing.Program;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.ReferenceIterator;
import ghidra.program.model.symbol.Symbol;
import ghidra.program.model.symbol.SymbolIterator;
import ghidra.program.model.symbol.SymbolTable;

public class ExportAnalysis extends GhidraScript {
    private Program program;

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            throw new IllegalArgumentException(
                "usage: ExportAnalysis.java <output-dir> [decompile-targets.txt]");
        }
        File outDir = new File(args[0]);
        if (!outDir.isDirectory() && !outDir.mkdirs()) {
            throw new IOException("cannot create output directory: " + outDir);
        }
        program = currentProgram;

        exportFunctions(new File(outDir, "functions.csv"));
        exportSymbols(new File(outDir, "symbols.csv"));
        exportStrings(new File(outDir, "strings.csv"));
        exportImports(new File(outDir, "imports.csv"));
        exportExports(new File(outDir, "exports.csv"));

        if (args.length > 1) {
            List<String> targets = readLines(new File(args[1]));
            decompileTargets(targets, new File(outDir, "decompiled"));
        }
    }

    private void exportFunctions(File file) throws IOException {
        try (BufferedWriter w = writer(file)) {
            w.write("address,rva,name,namespace,size,instructions," +
                    "is_thunk,is_external,is_noreturn,cc,params,return_type,signature," +
                    "callers,callees\n");
            FunctionIterator it = program.getFunctionManager().getFunctions(true);
            while (it.hasNext() && !monitor.isCancelled()) {
                Function f = it.next();
                Address ep = f.getEntryPoint();
                Set<String> callers = new LinkedHashSet<>();
                for (Function caller : f.getCallingFunctions(monitor)) {
                    callers.add(caller.getName() + "@" + hex(caller.getEntryPoint()));
                }
                Set<String> callees = new LinkedHashSet<>();
                for (Function callee : f.getCalledFunctions(monitor)) {
                    callees.add(callee.getName() + "@" + hex(callee.getEntryPoint()));
                }
                DataType rt = f.getReturnType();
                long instructionCount = 0;
                var insns = program.getListing().getInstructions(f.getBody(), true);
                while (insns.hasNext()) {
                    insns.next();
                    instructionCount++;
                }
                w.write(csv(hex(ep)) + "," + csv(rva(ep)) + "," + csv(f.getName()) + "," +
                        csv(namespace(f)) + "," + f.getBody().getNumAddresses() + "," +
                        instructionCount + "," + f.isThunk() + "," +
                        f.isExternal() + "," + f.hasNoReturn() + "," +
                        csv(f.getCallingConventionName()) + "," + f.getParameterCount() + "," +
                        csv(rt == null ? "" : rt.getName()) + "," +
                        csv(f.getPrototypeString(false, false)) + "," +
                        csv(String.join(";", callers)) + "," +
                        csv(String.join(";", callees)) + "\n");
            }
        }
    }

    private void exportSymbols(File file) throws IOException {
        try (BufferedWriter w = writer(file)) {
            w.write("address,rva,name,type,namespace,source,primary,external\n");
            SymbolTable table = program.getSymbolTable();
            SymbolIterator it = table.getAllSymbols(true);
            while (it.hasNext() && !monitor.isCancelled()) {
                Symbol s = it.next();
                Address a = s.getAddress();
                w.write(csv(hex(a)) + "," + csv(rva(a)) + "," + csv(s.getName()) + "," +
                        csv(s.getSymbolType().toString()) + "," +
                        csv(s.getParentNamespace().getName(true)) + "," +
                        csv(s.getSource().toString()) + "," + s.isPrimary() + "," +
                        s.isExternal() + "\n");
            }
        }
    }

    private void exportStrings(File file) throws IOException {
        try (BufferedWriter w = writer(file)) {
            w.write("address,rva,value,length,refs\n");
            DataIterator it = program.getListing().getDefinedData(true);
            while (it.hasNext() && !monitor.isCancelled()) {
                Data d = it.next();
                Object value = d.getValue();
                if (!(value instanceof String)) {
                    continue;
                }
                String text = (String) value;
                if (text.isEmpty()) {
                    continue;
                }
                Set<String> refs = new LinkedHashSet<>();
                ReferenceIterator refIt = program.getReferenceManager()
                        .getReferencesTo(d.getAddress());
                while (refIt.hasNext()) {
                    Reference ref = refIt.next();
                    Address from = ref.getFromAddress();
                    Function f = program.getFunctionManager().getFunctionContaining(from);
                    refs.add(hex(from) + (f == null ? "" : ":" + f.getName()));
                }
                w.write(csv(hex(d.getAddress())) + "," + csv(rva(d.getAddress())) + "," +
                        csv(text) + "," + d.getLength() + "," +
                        csv(String.join(";", refs)) + "\n");
            }
        }
    }

    private void exportImports(File file) throws IOException {
        try (BufferedWriter w = writer(file)) {
            w.write("address,rva,library,name\n");
            SymbolIterator it = program.getSymbolTable().getExternalSymbols();
            while (it.hasNext() && !monitor.isCancelled()) {
                Symbol s = it.next();
                String ns = s.getParentNamespace().getName(true);
                w.write(csv(hex(s.getAddress())) + "," + csv(rva(s.getAddress())) + "," +
                        csv(ns) + "," + csv(s.getName()) + "\n");
            }
        }
    }

    private void exportExports(File file) throws IOException {
        try (BufferedWriter w = writer(file)) {
            w.write("address,rva,name\n");
            var it = program.getSymbolTable().getExternalEntryPointIterator();
            while (it.hasNext() && !monitor.isCancelled()) {
                Address a = it.next();
                for (Symbol s : program.getSymbolTable().getSymbols(a)) {
                    w.write(csv(hex(a)) + "," + csv(rva(a)) + "," +
                            csv(s.getName()) + "\n");
                }
            }
        }
    }

    private void decompileTargets(List<String> targets, File dir) throws Exception {
        if (!dir.isDirectory() && !dir.mkdirs()) {
            throw new IOException("cannot create output directory: " + dir);
        }
        DecompInterface decomp = new DecompInterface();
        decomp.toggleCCode(true);
        decomp.toggleSyntaxTree(true);
        if (!decomp.openProgram(program)) {
            throw new IOException("decompiler failed to open program: " +
                                  decomp.getLastMessage());
        }
        try {
            for (String target : targets) {
                if (target.isBlank() || target.startsWith("#")) {
                    continue;
                }
                Function f = findFunction(target.trim());
                if (f == null) {
                    println("decompile target not found: " + target);
                    continue;
                }
                DecompileResults res = decomp.decompileFunction(f, 120, monitor);
                String c;
                if (res.decompileCompleted()) {
                    c = res.getDecompiledFunction().getC();
                } else {
                    c = "// decompilation failed: " + res.getErrorMessage() + "\n";
                }
                String stem = hex(f.getEntryPoint()).replace("0x", "") + "_" +
                              f.getName().replaceAll("[^A-Za-z0-9_.-]+", "_") + ".c";
                try (BufferedWriter w = writer(new File(dir, stem))) {
                    w.write("// " + f.getPrototypeString(false, false) + "\n");
                    w.write("// entry " + hex(f.getEntryPoint()) + " rva " +
                            rva(f.getEntryPoint()) + "\n\n");
                    w.write(c);
                }
                println("decompiled " + f.getName() + " @ " + hex(f.getEntryPoint()));
            }
        } finally {
            decomp.dispose();
        }
    }

    private Function findFunction(String target) {
        Address a = null;
        try {
            String s = target.startsWith("0x") ? target.substring(2) : target;
            a = program.getAddressFactory().getAddress(s);
        } catch (Exception ignored) {
        }
        if (a != null) {
            Function f = program.getFunctionManager().getFunctionAt(a);
            if (f != null) {
                return f;
            }
        }
        for (Function f : program.getFunctionManager().getFunctions(true)) {
            if (f.getName().equals(target)) {
                return f;
            }
        }
        return null;
    }

    private String namespace(Function f) {
        return f.getParentNamespace() == null ? "" : f.getParentNamespace().getName(true);
    }

    private String rva(Address a) {
        if (a == null) {
            return "";
        }
        return "0x" + Long.toHexString(a.getOffset() - program.getImageBase().getOffset());
    }

    private String hex(Address a) {
        return a == null ? "" : "0x" + Long.toHexString(a.getOffset());
    }

    private static List<String> readLines(File file) throws IOException {
        List<String> lines = new ArrayList<>();
        try (var reader = new java.io.BufferedReader(new java.io.FileReader(file))) {
            String line;
            while ((line = reader.readLine()) != null) {
                lines.add(line);
            }
        }
        return lines;
    }

    private static BufferedWriter writer(File file) throws IOException {
        return new BufferedWriter(new FileWriter(file));
    }

    private static String csv(String value) {
        if (value == null) {
            return "";
        }
        if (value.indexOf(',') >= 0 || value.indexOf('"') >= 0 ||
                value.indexOf('\n') >= 0 || value.indexOf('\r') >= 0) {
            return "\"" + value.replace("\"", "\"\"") + "\"";
        }
        return value;
    }
}
