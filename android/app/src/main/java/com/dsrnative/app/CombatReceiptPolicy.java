package com.dsrnative.app;
final class CombatReceiptPolicy {
    private CombatReceiptPolicy(){}
    static boolean acknowledge(int previous,int offered,int received){return received>previous&&received<=offered;}
    static boolean newReceipt(int previous,int received){return received>0&&received>previous;}
    static boolean valid(int before,int after,int age){return before>0&&before<=10000000&&after>=0&&after<before&&age>=0&&age<=3000;}
}
