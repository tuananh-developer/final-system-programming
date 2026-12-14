# Test Cases

| ID    | Scenario                     | Expected Result                                      |
| ----- | ---------------------------- | ---------------------------------------------------- |
| TC-01 | Copy a text file             | Destination content matches source                   |
| TC-02 | Copy a binary file           | Destination bytes match source                       |
| TC-03 | Copy an empty file           | Empty destination file is created                    |
| TC-04 | Copy a nested directory      | All supported files and subdirectories are copied    |
| TC-05 | Copy an empty directory      | Empty destination directory is created               |
| TC-06 | Source does not exist        | Program reports an error                             |
| TC-07 | Destination already exists   | Program asks for overwrite, skip, batch decision, or cancel |
| TC-08 | Destination is inside source | Program rejects the operation                        |
| TC-09 | Source is a symbolic link    | Destination contains a symbolic link with the same target text |
| TC-10 | Missing read permission      | Copy fails and an error is reported                  |
| TC-11 | Recursive copy encounters an unsupported entry | Copy fails and the created destination tree is removed |
| TC-12 | Dangling symbolic link       | Dangling link is copied without following its target |
| TC-13 | File/directory timestamps    | Destination access and modification times match source where supported |
| TC-14 | Recursive copy read failure  | Injected read error is returned and newly created destination tree is removed |
