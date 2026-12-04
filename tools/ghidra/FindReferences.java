// Reports references to addresses or symbol names listed in a text file.
// Usage (headless post-script):
//   FindReferences.java <targets.txt> <references.csv>
//
// Each target line is a hex address (optional 0x prefix) or an exact symbol
// name.  Blank lines and lines starting with '#' are ignored.

import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.ReferenceIterator;
import ghidra.program.model.symbol.Symbol;

public class FindReferences extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length != 2) {
            throw new IllegalArgumentException(
                "usage: FindReferences.java <targets.txt> <references.csv>");
        }
        List<String> targets = readLines(new File(args[0]));
        try (BufferedWriter w = new BufferedWriter(new FileWriter(args[1]))) {
            w.write("target,from,from_rva,function,type,is_call,instruction\n");
            for (String target : targets) {
                if (target.isBlank() || target.startsWith("#")) {
                    continue;
                }
                List<Address> addresses = resolve(target.trim());
                if (addresses.isEmpty()) {
                    println("target not found: " + target);
                    continue;
                }
                for (Address to : addresses) {
                    ReferenceIterator refs =
                        currentProgram.getReferenceManager().getReferencesTo(to);
                    while (refs.hasNext() && !monitor.isCancelled()) {
                        Reference ref = refs.next();
                        Address from = ref.getFromAddress();
                        Function f = currentProgram.getFunctionManager()
                                                  .getFunctionContaining(from);
                        Instruction insn =
                            currentProgram.getListing().getInstructionAt(from);
                        w.write(csv(target.trim()) + "," + hex(from) + "," +
                                csv(rva(from)) + "," +
                                csv(f == null ? "" : f.getName() + "@" + hex(f.getEntryPoint())) +
                                "," + csv(ref.getReferenceType().toString()) + "," +
                                ref.getReferenceType().isCall() + "," +
                                csv(insn == null ? "" : insn.toString()) + "\n");
                    }
                }
            }
        }
    }

    private List<Address> resolve(String target) {
        List<Address> result = new ArrayList<>();
        Address address = null;
        try {
            String s = target.startsWith("0x") ? target.substring(2) : target;
            address = currentProgram.getAddressFactory().getAddress(s);
        } catch (Exception ignored) {
        }
        if (address != null) {
            result.add(address);
            return result;
        }
        for (Symbol s : currentProgram.getSymbolTable().getSymbols(target)) {
            result.add(s.getAddress());
        }
        return result;
    }

    private String rva(Address a) {
        return "0x" + Long.toHexString(a.getOffset() -
                                       currentProgram.getImageBase().getOffset());
    }

    private String hex(Address a) {
        return "0x" + Long.toHexString(a.getOffset());
    }

    private static List<String> readLines(File file) throws IOException {
        List<String> lines = new ArrayList<>();
        try (BufferedReader reader = new BufferedReader(new FileReader(file))) {
            String line;
            while ((line = reader.readLine()) != null) {
                lines.add(line);
            }
        }
        return lines;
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
